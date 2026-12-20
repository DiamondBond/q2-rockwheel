/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2005 by Miika Pekkarinen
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

/*
 *                    TagCache API
 *
 *       ----------x---------x------------------x-----
 *                 |         |                  |              External
 * +---------------x-------+ |       TagCache   |              Libraries
 * | Modification routines | |         Core     |
 * +-x---------x-----------+ |                  |
 *   | (R/W)   |             |                  |           |
 *   |  +------x-------------x-+  +-------------x-----+     |
 *   |  |                      x==x Filters & clauses |     |
 *   |  | Search routines      |  +-------------------+     |
 *   |  |                      x============================x DirCache
 *   |  +-x--------------------+                            | (optional)
 *   |    | (R)                                             |
 *   |    | +-------------------------------+  +---------+  |
 *   |    | | DB Commit (sort,unique,index) |  |         |  |
 *   |    | +-x--------------------------x--+  | Control |  |
 *   |    |   | (R/W)                    | (R) | Thread  |  |
 *   |    |   | +----------------------+ |     |         |  |
 *   |    |   | | TagCache DB Builder  | |     +---------+  |
 *   |    |   | +-x-------------x------+ |                  |
 *   |    |   |   | (R)         | (W)    |                  |
 *   |    |   |   |          +--x--------x---------+        |
 *   |    |   |   |          | Temporary Commit DB |        |
 *   |    |   |   |          +---------------------+        |
 * +-x----x-------x--+                                      |
 * | TagCache RAM DB x==\(W) +-----------------+            |
 * +-----------------+   \===x                 |            |
 *   |    |   |   |      (R) |  Ram DB Loader  x============x DirCache
 * +-x----x---x---x---+   /==x                 |            | (optional)
 * | Tagcache Disk DB x==/   +-----------------+            |
 * +------------------+                                     |
 *
 */

#if !defined(PLUGIN)

/*#define LOGF_ENABLE*/
/*#define LOGF_CLAUSES define to enable logf clause matching (LOGF_ENABLE req'd) */

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#ifdef APPLICATION
#include <unistd.h> /* readlink() */
#include <limits.h> /* PATH_MAX */
#endif
#include "config.h"
#include "ata_idle_notify.h"
#include "thread.h"
#include "kernel.h"
#include "system.h"
#include "logf.h"
#include "string-extra.h"
#include "usb.h"
#include "metadata.h"
#include "tagcache.h"
#include "applimits.h"
#include "yesno.h"
#include "core_alloc.h"
#include "crc32.h"
#include "misc.h"
#include "settings.h"
#include "dir.h"
#include "pathfuncs.h"
#ifndef __PCTOOL__
#include "disk_use.h"
#endif
#include "debug.h"
#include "dircache.h"
#include "errno.h"
#include "sortkey.h"
#include "radix_sort.h"
#ifdef __PCTOOL__
#define qsort_yielding qsort
#endif

#ifndef __PCTOOL__
#include "lang.h"
#include "eeprom_settings.h"
#include "itunesdb.h"
#include "album_years.h"
#include "synced_covers.h"
#ifndef __PCTOOL__
#include "album_copyright.h"
#endif
#include "root_menu.h"
#include "audio.h"
#ifndef PLUGIN
#include <stddef.h>
#include "music_search.h"
#include "smart_playlists.h"
#include "library_playlists.h"
#include "timefuncs.h"
#include "scrobbler.h"
#include "listening_history.h"
#include "history_build.h"
#include "storage.h"
#include "panic.h"
#include "crash_log.h"
#include "version.h"
#include "file_write.h"
#include "list_covers.h"
#include "artist_rows.h"
#include "playback.h"
#endif
#endif
#define USR_CANCEL false
#else/*!defined(PLUGIN)*/
#define USR_CANCEL (tc_stat.commit_delayed == true)
#define qsort_yielding qsort /* the plugin's, rb->qsort */
#endif /*!defined(PLUGIN)*/
/* the library check's fingerprint, which has it skipped when nothing it
   reads changed (fp_check_skip()) */
#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__) && !defined(PLUGIN)
#define TAGCACHE_FINGERPRINT
#endif
#if defined(PLUGIN) || defined(__PCTOOL__)
#define health_note(...) do { } while (0) /* the firmware's own log */
#define health_fat_reads(reads, us) (*(reads) = *(us) = 0)
#define health_note_fat_reads(...) do { } while (0)
#else
#include "health_log.h"
#endif
/*
 * Define this to support non-native endian tagcache files.
 * Databases are always written in native endian so this is
 * basically only necessary to support databases generated
 * by the PC database tool.
 *
 * Adds around 0.5-1.0k of code.
 */
#define TAGCACHE_SUPPORT_FOREIGN_ENDIAN

/* Allow a little drift to the filename ordering (should not be too high/low). */
#define POS_HISTORY_COUNT 4

/* RockWheel's own format, "RWD" and its number. Raise it for any layout
   change (the asserts below) or a change in what a tag means (they can't
   see it). */
#define TAGCACHE_FORMAT 3
#define TAGCACHE_MAGIC  (0x52574400 | TAGCACHE_FORMAT)
/* older layouts whose statistics are restored: RockWheel up to 1.3, Rockbox */
#define TAGCACHE_MAGIC_ROCKWHEEL 0x54434811
#define TAGCACHE_MAGIC_ROCKBOX   0x54434810

/* Dump store/restore header version 'TCSxx'. */
#define TAGCACHE_STATEFILE_MAGIC 0x54435301

/* How much to allocate extra space for ramcache. */
#define TAGCACHE_RESERVE 32768

/*
 * Define how long one entry must be at least (longer -> less memory at commit).
 * Must be at least 4 bytes in length for correct alignment.
 */
#define TAGFILE_ENTRY_CHUNK_LENGTH   8

/* Used to guess the necessary buffer size at commit. */
#define TAGFILE_ENTRY_AVG_LENGTH   16

/* Max events in the internal tagcache command queue. */
#define TAGCACHE_COMMAND_QUEUE_LENGTH 32

/* Idle time before committing events in the command queue. */
#define TAGCACHE_COMMAND_QUEUE_COMMIT_DELAY  HZ*2

/* Dont commit database_tmp data. */
#define TAGCACHE_FILE_NOCOMMIT  "database_commit.ignore"

/* Temporary database containing new tags to be committed to the main db. */
#define TAGCACHE_FILE_TEMP       "database_tmp.tcd"

/* The entries the scan's adds again, as their files or their tags in
   iTunesDB changed: the commit of its file deletes them as it takes their
   new ones, so that the database loses none before those are whole
   (commit_replaced()). Made and removed with the scan's file. */
#define TAGCACHE_FILE_REPLACED   "database_replaced.tcd"
/* There while a commit owes the pass that deletes the strings no entry uses
   any more, as one cut short or failed left them (commit_replaced()) */
#define TAGCACHE_FILE_SWEEP      "database_sweep.tcd"

/* The main database master index and numeric data. */
#define TAGCACHE_FILE_MASTER     "database_idx.tcd"

/* The main database string data. */
#define TAGCACHE_FILE_INDEX      "database_%d.tcd"

/* A commit writes the master index and the sorted tag files anew under
   these names, and puts them in place of the old ones once all are done. */
#define TAGCACHE_FILE_MASTER_NEW "database_idx.new"
#define TAGCACHE_FILE_INDEX_NEW  "database_%d.new"

/* How to undo a commit a reboot cut short, or to finish it. */
#define TAGCACHE_FILE_JOURNAL    "database_journal.tcd"

/* ASCII dumpfile of the DB contents. */
#define TAGCACHE_FILE_CHANGELOG  "database_changelog.txt"

/* Serialized DB. */
#define TAGCACHE_STATEFILE       "database_state.tcd"

/* There once a scan has read the compilation mark of every song outside
   Finder's folder, which the entries a firmware before had made lack
   (compilations_due) */
#define TAGCACHE_FILE_COMPILATIONS "database_compilations.tcd"
/* The same for their explicit marks and copyrights (advisories_due) */
#define TAGCACHE_FILE_ADVISORIES "database_advisory.tcd"
/* and for the album artist given of those marked part of a compilation
   (albumartists.due) */
#define TAGCACHE_FILE_ALBUMARTISTS "database_albumartists.tcd"

/* The Sort fields and the order's mark are the firmware's: the commit's
   plugin and the PC's database tool sort by the names alone, and leave the
   firmware to sort again once */
#if !defined(PLUGIN) && !defined(__PCTOOL__)
#define TAGCACHE_SORT_FIELDS

/* The rules and the Sort fields the tag files were sorted by at a commit: a
   database sorted otherwise, as by an older firmware, is sorted again once
   (order_stale()) */
#define TAGCACHE_FILE_ORDER      "database_order.tcd"
#define TAGCACHE_FILE_ORDER_NEW  "database_order.new"
#define ORDER_MAGIC              0x52424f52 /* "RBOR" */
/* The Sort fields of the songs outside Finder's folder, from their files'
   tags (tagcache.h): those the database has, its next ones from a commit
   until it's done, and those of the songs a scan found, until committed */
#define TAGCACHE_FILE_SORT       "database_sort.tcd"
#define TAGCACHE_FILE_SORT_NEW   "database_sort.new"
#define TAGCACHE_FILE_SORT_SCAN  "database_sort_tmp.tcd"
struct order_mark {
    uint32_t magic;
    uint32_t rules;     /* ORDER_RULES() */
    int32_t commitid;   /* of the database sorted */
    uint32_t finder;    /* the crc of Finder's Sort fields it had */
};
/* The rules: SORTKEY_RULES_VERSION, and above it the alphabets sorted before
   the Latin one, the menu language's (sortkey.h); none, as in the marks from
   before there were any, leaves it the version alone. In the top bit, the
   names sorted by themselves alone, Settings > Use Sort Fields Off: none in
   the marks from before there was the setting, which went by the Sort
   fields. A firmware from then takes the bit for an alphabet first that no
   letter has, which orders nothing otherwise (sortkey.c's alphabet_place()),
   and finds the mark stale for its rules: it sorts the database again once,
   by the Sort fields. */
#define ORDER_NAMES_ONLY     0x80000000u
#define ORDER_RULES(first, fields) \
    (SORTKEY_RULES_VERSION | (uint32_t)(first) << 16 \
     | ((fields) ? 0 : ORDER_NAMES_ONLY))
#define ORDER_VERSION(rules) ((rules) & 0xffff)
#define ORDER_FIRST(rules)   (((rules) & ~ORDER_NAMES_ONLY) >> 16)
#define ORDER_FIELDS(rules)  (!((rules) & ORDER_NAMES_ONLY))
/* After the mark, the letters Quick Scroll shows over lists of names
   (sortkey_initial()), as the tag files it marks have them: for each tag a
   list can be of, where each letter begins in its file, noted as the commit
   writes it, from what it sorted by, the Sort field if a name has one and
   Use Sort Fields is On. A tag's ideographs, each a letter of its own, may
   run out of its room: from the last place kept on, the letter isn't
   known. */
#define INITIALS_PER_TAG 96
/* Han's letters at most, of a commit that has it first (tempbuf_sort()) */
#define INITIALS_HAN_FIRST 40
static const unsigned char initial_tags[] = {
    tag_artist, tag_album, tag_genre, tag_title, tag_composer, tag_albumartist,
    tag_virt_canonicalartist,
};
#define INITIAL_TAGS ARRAYLEN(initial_tags)
static struct initials {
    uint16_t count[INITIAL_TAGS];
    int32_t seek[INITIAL_TAGS][INITIALS_PER_TAG];
    uint16_t letter[INITIAL_TAGS][INITIALS_PER_TAG]; /* 0 for none */
} initials;
/* the commit id of the database they're of, -1 while they're of none */
static int32_t initials_commit = -1;

/* a database of another format, set aside for its statistics while this one
   is built; the mark goes last, after the import */
#define TAGCACHE_RESTORE
#define TAGCACHE_FILE_OLD_MASTER "database_old_idx.tcd"
#define TAGCACHE_FILE_OLD_NAMES  "database_old_4.tcd" /* tag_filename's */
#define TAGCACHE_FILE_OLD_MARK   "database_old.tcd"

/* The firmware's commit leaves the deleted entries out and numbers the rest
   anew; the commit's plugin and the PC's tool keep them */
#define TAGCACHE_COMPACT
/* the deleted entries of the database of a commit id, for the boot */
#define TAGCACHE_FILE_DEAD        "database_dead.tcd"
#endif /* !PLUGIN && !__PCTOOL__ */

/* Flags */
#define FLAG_DELETED     0x0001  /* Entry has been removed from db */
#define FLAG_DIRCACHE    0x0002  /* Filename is a dircache pointer */
#define FLAG_DIRTYNUM    0x0004  /* Numeric data has been modified */
#define FLAG_TRKNUMGEN   0x0008  /* Track number has been generated  */
#define FLAG_RESURRECTED 0x0010  /* Statistics data has been resurrected */
/* temp file only: restored statistics; keep its commit id, even 0 */
#define FLAG_RESTORED    0x0020
/* The file's tags say it's part of a compilation (struct mp3entry's
   compilation): Music > Compilations lists it, if outside Finder's folder,
   whose songs have iTunesDB's mark (ITUNESDB_COMPILATION). In the flags,
   which every format keeps as they are, as an older firmware does */
#define FLAG_COMPILATION 0x0040
/* Explicit, as iTunes marks a song (ID3_ADVISORY_EXPLICIT): iTunesDB's for
   Finder's songs (mhit+0x92), the file's tags' for the others; kept in the
   flags as FLAG_COMPILATION is. The badge after a song's title goes by it
   (tagcache_track_explicit()) */
#define FLAG_EXPLICIT    0x0080
/* The file's tags give an album artist, before add_tagcache() takes the
   artist for one they don't: a compilation's album of its name and that
   album artist rather than one of its name (album_years.c). Outside
   Finder's folder, whose songs have iTunesDB's mark (ITUNESDB_ALBUMARTIST);
   kept in the flags as FLAG_COMPILATION is. In a database made before it,
   the one read for it (albumartists) sets it on FLAG_COMPILATION's songs
   alone: of another song it says nothing */
#define FLAG_ALBUMARTIST 0x0100

/* an entry of TAGCACHE_FILE_REPLACED, after its magic: the entry the scan
   added again, as it was then */
struct replaced_entry {
    int32_t idx_id;
    int32_t name_seek;  /* its tag_seek[tag_filename] */
    int32_t mtime;      /* its tag_seek[tag_mtime] */
    int32_t unused;
};

#ifdef __PCTOOL__
#define yield() do { } while(0)
#define sim_sleep(timeout) do { } while(0)
#define do_timed_yield() do { } while(0)
static void db_log(const char *prefix, const char *msg);
#endif

#ifdef __PCTOOL__
#define DB_LOG(__prefix, __file) db_log(__prefix, __file)
#else
#define DB_LOG(...)
#endif

#ifndef __PCTOOL__
/* Tag Cache thread. */
static struct event_queue tagcache_queue SHAREDBSS_ATTR;
static long tagcache_stack[(DEFAULT_STACK_SIZE + 0x4000)/sizeof(long)];
static const char tagcache_thread_name[] = "tagcache";
#endif

/* Previous path when scanning directory tree recursively. */
static char curpath[TAGCACHE_BUFSZ];
/* Shared buffer for several build_index fns to reduce stack usage */
static char build_idx_buf[TAGCACHE_BUFSZ];
static const long build_idx_bufsz = sizeof(build_idx_buf);
/* Used when removing duplicates. */
static char *tempbuf;     /* Allocated when needed. */
static long tempbufidx;   /* Current location in buffer. */
static size_t tempbuf_size; /* Buffer size (TEMPBUF_SIZE). */
static long tempbuf_left; /* Buffer space left. */
static long tempbuf_pos;
#ifndef __PCTOOL__
static int tempbuf_handle;
/* tagcache_commit_holds_memory()'s: written by the database's thread only */
static volatile bool tempbuf_core_held = false;
#endif

#define SORTED_TAGS_COUNT 9
#define TAGCACHE_IS_UNIQUE(tag) TAGCACHE_TAG_IN(TAGCACHE_UNIQUE_TAGS, tag)
#define TAGCACHE_IS_NUMERIC_OR_NONUNIQUE(tag) \
    TAGCACHE_TAG_IN(TAGCACHE_NUMERIC_TAGS | ~TAGCACHE_UNIQUE_TAGS, tag)

/* Uniqued tags (we can use these tags with filters and conditional clauses). */
#define TAGCACHE_UNIQUE_TAGS (TAG_BIT(tag_artist) | TAG_BIT(tag_album) | \
    TAG_BIT(tag_genre) | TAG_BIT(tag_composer) | TAG_BIT(tag_comment) | \
    TAG_BIT(tag_albumartist) | TAG_BIT(tag_grouping) | \
    TAG_BIT(tag_virt_canonicalartist))

/* String presentation of the tags defined in tagcache.h. Must be in correct order! */
static const char * const tags_str[] = { "artist", "album", "genre", "title",
    "filename", "composer", "comment", "albumartist", "grouping", "year",
    "discnumber", "tracknumber", "canonicalartist", "bitrate", "length",
    "playcount", "rating", "playtime", "lastplayed", "commitid", "mtime",
    "lastelapsed", "lastoffset", "date", "dateadded"
#if !defined(LOGF_ENABLE) || !defined(LOGF_CLAUSES)
};
#define logf_clauses(...) do { } while(0)
#else /* strings for logf debugging */
    "tag_virt_basename", "tag_virt_length_min", "tag_virt_length_sec",
    "tag_virt_playtime_min", "tag_virt_playtime_sec",
    "tag_virt_entryage", "tag_virt_autoscore", "tag_virt_kind",
    "tag_virt_compilation"
};
/* more debug strings */
static const char * const tag_type_str[] = {
    [clause_none] = "clause_none", [clause_is] = "clause_is",
    [clause_is_not] = "clause_is_not", [clause_gt] = "clause_gt",
    [clause_gteq] = "clause_gteq", [clause_lt] = "clause_lt",
    [clause_lteq] = "clause_lteq", [clause_contains] = "clause_contains",
    [clause_not_contains] = "clause_not_contains",
    [clause_begins_with] = "clause_begins_with",
    [clause_not_begins_with] = "clause_not_begins_with",
    [clause_ends_with] = "clause_ends_with",
    [clause_not_ends_with] = "clause_not_ends_with",
    [clause_oneof] = "clause_oneof",
    [clause_contains_oneof] = "clause_contains_oneof",
    [clause_begins_oneof] = "clause_begins_oneof",
    [clause_ends_oneof] = "clause_ends_oneof",
    [clause_not_oneof] = "clause_not_oneof",
    [clause_not_contains_oneof] = "clause_not_contains_oneof",
    [clause_not_begins_oneof] = "clause_not_begins_oneof",
    [clause_not_ends_oneof] = "clause_not_ends_oneof",
    [clause_logical_or] = "clause_logical_or"
 };
#define logf_clauses logf
#endif /* !defined(LOGF_ENABLE) || !defined(LOGF_CLAUSES) */

#if defined(PLUGIN)
char *itoa_buf(char *buf, size_t bufsz, long int i)
{
    snprintf(buf, bufsz, "%ld", i);
    return buf;
}
#endif

/* Status information of the tagcache. */
static struct tagcache_stat tc_stat;

/* Queue commands. */
enum tagcache_queue {
    Q_STOP_SCAN = 0,
    Q_START_SCAN,
    Q_IMPORT_CHANGELOG,
    Q_UPDATE,
    Q_REBUILD,
    Q_IMPORT_ITUNES,
    Q_SYNCED,
    Q_COVERS_CHANGED,
    Q_CHECK_OUTSIDE,
    Q_LOAD_RAM,
    Q_RESORT,
    Q_HISTORY_BUILD, /* Listening History's report (history_request()) */
    Q_MAKE_SLIDES,   /* Cover Flow's slides after USB */
    Q_FILE_REFS,     /* the files' references after a check skipped or a
                        pass stopped */

    /* Internal tagcache command queue. */
    CMD_UPDATE_MASTER_HEADER,
    CMD_UPDATE_NUMERIC,
};

struct tagcache_command_entry {
    int32_t command;
    int32_t idx_id;
    int32_t tag;
    int32_t data;
};

#ifndef __PCTOOL__
static struct tagcache_command_entry command_queue[TAGCACHE_COMMAND_QUEUE_LENGTH];
static volatile int command_queue_widx = 0;
static volatile int command_queue_ridx = 0;
static struct mutex command_queue_mutex SHAREDBSS_ATTR;
#endif

/* Tag database structures. */

/* Variable-length tag entry in tag files. */
struct tagfile_entry {
    int32_t tag_length;  /* Length of the data in bytes including '\0' */
    int32_t idx_id;      /* Corresponding entry location in index file of not unique tags */
    char tag_data[0];  /* Begin of the tag data */
};

/* Fixed-size tag entry in master db index. */
struct index_entry {
    int32_t tag_seek[TAG_COUNT]; /* Location of tag data or numeric tag data */
    int32_t flag;                /* Status flags */
};

/* Header is the same in every file. */
struct tagcache_header {
    int32_t magic;       /* Header version number */
    int32_t datasize;    /* Data size in bytes */
    int32_t entry_count; /* Number of entries in this file */
};

struct master_header {
    struct tagcache_header tch;
    int32_t serial; /* Increasing counting number */
    int32_t commitid; /* Number of commits so far */
    int32_t dirty;
    /* so other formats can read the statistics */
    int32_t header_size;
    int32_t entry_size;
};

static struct master_header current_tcmh;

/* a commit of no new entries goes through, to sort the database again */
static bool commit_resorting;
/* the alphabets the commit sorts before the Latin one (sortkey.h): the menu
   language's; none for the commit's plugin and the PC's database tool */
static unsigned commit_first;
#ifdef TAGCACHE_SORT_FIELDS
/* The commit sorts a name by its Sort field, if it has one: Settings > Use
   Sort Fields, as it is at the commit's start. Off, by the name itself, as
   one without; the Sort fields are kept all the same, for the setting On
   again (write_sort_files()). And how the database's files were sorted, as
   their mark says: -1 for not known, without a mark of these rules and of
   this database, which order_stale() finds stale. */
static bool commit_sort_fields = true;
static int db_sort_fields = -1;
#endif


#ifdef HAVE_TC_RAMCACHE

#define TC_ALIGN_PTR(p, type, gap_out_p) \
    ({ typeof (p) __p = (p);                                  \
       typeof (p) __palgn = ALIGN_UP(__p, __alignof__(type)); \
       *(gap_out_p) = (char *)__palgn - (char *)__p;          \
       __palgn; })

#define IF_TCRCDC(...) IF_DIRCACHE(__VA_ARGS__)

#ifdef HAVE_DIRCACHE
#define tcrc_dcfrefs \
    ((struct dircache_fileref *)(tcramcache.hdr->tags[tag_filename] + \
                                  sizeof (struct tagcache_header)))
#endif /* HAVE_DIRCACHE */

/* Header is created when loading database to ram. */
struct ramcache_header {
    char *tags[TAG_COUNT];       /* Tag file content (dcfrefs if tag_filename) */
    int entry_count[TAG_COUNT];  /* Number of entries in the indices. */
    struct index_entry indices[0]; /* Master index file content */
};

#ifdef HAVE_EEPROM_SETTINGS
struct statefile_header {
    int32_t magic;                /* Statefile version number */
    struct master_header mh;      /* Header from the master index */
    struct ramcache_header *hdr;  /* Old load address of hdr for relocation */
    struct tagcache_stat tc_stat;
};
#endif /* HAVE_EEPROM_SETTINGS */

/* In-RAM ramcache structure (not persisted) */
static struct tcramcache
{
    struct ramcache_header *hdr;      /* allocated ramcache_header */
    int handle;                       /* buffer handle */
} tcramcache;

/* raised as the cache is let go or loaded: a reader on another thread
   compares it after a yield, as tc_stat.ramcache alone misses a free and a
   reload meanwhile, whose index may have fewer entries than its bounds */
static unsigned int ramcache_generation;

static inline void tcrc_buffer_lock(void)
{
    core_pin(tcramcache.handle);
}

static inline void tcrc_buffer_unlock(void)
{
    core_unpin(tcramcache.handle);
}

#else /* ndef HAVE_TC_RAMCACHE */

#define IF_TCRCDC(...)

#endif /* HAVE_TC_RAMCACHE */

/**
 * Full tag entries stored in a temporary file waiting
 * for commit to the cache. */
struct temp_file_entry {
    int32_t tag_offset[TAG_COUNT];
    int16_t tag_length[TAG_COUNT];
    int32_t flag;
    int32_t data_length;
};

_Static_assert(TAGCACHE_FORMAT == 3 && TAG_COUNT == 25
               && sizeof(struct index_entry) == 104
               && sizeof(struct master_header) == 32
               && sizeof(struct temp_file_entry) == 160,
               "the database's layout changed: raise TAGCACHE_FORMAT");
/* Fixed for good, so formats restore each other: the statistics' tag
   positions, the flags as the last word, the header's start, the names
   file's entries; a rating 0..10, a last play below 0x40000000 a serial, else
   a time; the date added in local seconds, 0 unknown. */
_Static_assert(tag_filename == 4 && tag_playcount == 15 && tag_rating == 16
               && tag_playtime == 17 && tag_lastplayed == 18
               && tag_commitid == 19 && tag_lastelapsed == 21
               && tag_lastoffset == 22 && tag_dateadded == 24
               && offsetof(struct index_entry, flag)
                  == sizeof(struct index_entry) - sizeof(int32_t)
               && offsetof(struct master_header, tch.entry_count) == 8
               && offsetof(struct master_header, serial) == 12
               && offsetof(struct master_header, commitid) == 16
               && offsetof(struct master_header, header_size) == 24
               && offsetof(struct master_header, entry_size) == 28
               && sizeof(struct tagcache_header) == 12
               && sizeof(struct tagfile_entry) == 8,
               "the places of the statistics are kept for good");
_Static_assert(TAG_COUNT_ALL <= 64, "a tag past the masks: make them wider");

#ifndef TAGCACHE_RESTORE
static inline bool restoring(void) { return false; }
static inline bool restore_load(void) { return true; }
static inline void restore_free(void) {}
static inline void restore_apply(uint64_t hash, struct temp_file_entry *e)
{
    (void)hash; (void)e;
}
static inline void restore_numbers(struct master_header *mh) { (void)mh; }
#endif

struct tempbuf_id_list {
    long id;
    struct tempbuf_id_list *next;
};

struct tempbuf_searchidx {
    long idx_id;
    char *str;
    int seek;
    struct tempbuf_id_list idlist;
    /* what it sorts by, worked out as it's put in: from str + key, past its
       article, or from its Sort field after it; and its group, <Untagged>'s
       first (GROUP_UNTAGGED) and then sortkey_group()'s, each one higher */
    uint16_t key;
    uint8_t group;
};
#define GROUP_UNTAGGED 0

/* The strings of a unique tag in the commit by their crc: each was checked
   against every other one before, which went with the square of the
   library's size. Heads of chains by the crc's low bits, and each entry's
   next, -1 ending them. */
static int32_t *crc_heads, *crc_next;
static uint32_t crc_mask;

/* Lookup buffer for fixing messed up index while after sorting. */
static long commit_entry_count;
/* The master file while a commit works on it, in memory at the end of the
   commit's buffer: rewritten on the disk for every sorted tag, it took the
   commit longer than anything else. The entries already in the database
   come first, then the new ones. */
static struct master_header commit_mh;
static struct index_entry *commit_idx;
static size_t commit_full_size; /* of the buffer, with it */
static long lookup_buffer_depth;
static struct tempbuf_searchidx **lookup;

/* Used when building the temporary file. */
static int cachefd = -1, filenametag_fd;

/* the check without a sync, of the songs copied outside Finder's folder:
   what is in iPod_Control is iTunesDB's, not looked through */
static bool scan_outside;
#ifndef __PCTOOL__
static struct search_roots_ll *scan_roots; /* the scan's, for the count */
/* The bar of the check of the songs outside Finder's folder, in units of
   its work: an entry of each of its passes over the database, the
   songs gone and then Finder's (check_bar_entry()); a song its walk meets;
   CHECK_READ_UNITS more for each song whose tags it reads, counted once
   read (check_bar_step()); and a file of Finder's folder walked in the
   dircache before Finder's pass (synced_walk()). Planned as its first pass
   starts (check_bar_plan()), by what is known then: import_done goes from 0
   to the walk's start at check_walk_at, to Finder's folder at
   check_synced_at, to Finder's pass at check_pass_at, and to a unit short of
   import_total at that pass's end. Updating Library shows it as two steps,
   Checking Sideloaded Songs to check_synced_at and Scanning Synced Songs
   after it, a commit and a load between them as their own steps; or, after
   an import or after the boot's own work, as one (tagcache_get_step()). */
static int check_walk_at, check_synced_at, check_pass_at;
/* the units of the song whose tags the walk reads, counted as it goes on */
static int check_read_owed;
static uint32_t outside_images; /* their folders' images, as a sum */
static bool outside_images_valid;
#ifdef TAGCACHE_FINGERPRINT
/* the songs the check about to run walks past outside Finder's folder, as
   its fingerprint's walk counted them before it: -1 where it can't tell */
static int fp_outside_songs(void);
/* the check's songs outside Finder's folder kept, whose folder its walk
   doesn't go through: the fingerprint, which sums that walk, can't stand
   for them */
static int outside_unwalked;
static bool scan_walks_folder_of(const char *path);
/* the check's look at the files of Finder's folder went through */
static bool synced_pass_done;
#endif
/* The scan reads the tags of the songs outside Finder's folder it already
   has, which an older firmware added without their compilation marks: once,
   until a whole scan has (TAGCACHE_FILE_COMPILATIONS); and those it found
   marked */
static bool compilations_due;
static int compilations_found;
/* and for their explicit marks and copyrights, once, until a whole scan has
   (TAGCACHE_FILE_ADVISORIES); a mark not written, as with a disk's error,
   leaves them for the next scan */
static bool advisories_due;
static bool advisories_lost;
/* and for the album artist given of those marked part of a compilation,
   once (TAGCACHE_FILE_ALBUMARTISTS), as for the explicit marks: lost, a mark
   not written leaves the read for the next scan; found, the marks set, for
   which music's names are made again */
static struct {
    bool due;
    bool lost;
    int found;
} albumartists;
static bool db_file_exists(const char* filename);
#endif

/* The tag files and the temporary file are written through this, a block
 * at a time: a write() for each part of each entry took the iPod as long
 * for a few bytes as for a few KB, most of a commit, and 2.8 ms a new file
 * in a scan */
static char tagfile_wbuf[8192];
static size_t tagfile_wbuf_used;

static bool tagfile_wbuf_flush(int fd)
{
    ssize_t used = tagfile_wbuf_used;
    tagfile_wbuf_used = 0;
    return used == 0 || write(fd, tagfile_wbuf, used) == used;
}

static bool tagfile_wbuf_put(int fd, const void *data, size_t len)
{
    if (tagfile_wbuf_used + len > sizeof(tagfile_wbuf)
        && !tagfile_wbuf_flush(fd))
        return false;
    if (len > sizeof(tagfile_wbuf))
        return write(fd, data, len) == (ssize_t)len;
    memcpy(tagfile_wbuf + tagfile_wbuf_used, data, len);
    tagfile_wbuf_used += len;
    return true;
}

/* an import, a check or a commit left for want of room on the disk, until
   tagcache_take_no_space() */
static volatile bool no_space;
/* the scan stopped for a failed write or no room: its files are removed */
static bool scan_failed;

static void scan_write_failed(void)
{
    if (!scan_failed)
        health_note("library scan stopped: write failed, errno %d", errno);
    if (errno == ENOSPC)
        no_space = true;
    scan_failed = true;
}

/* Files and folders a pass over the disk went on without, for an error a
   later pass could see through: a folder or a song not opened, a folder's
   listing cut short by a read error, a song's read that failed, an entry
   not read, a gone file's entry not removed, a file the dircache couldn't
   say is there. Counted from each library check's start: its fingerprint
   isn't saved after one, and the next boot or USB session checks again. A
   song read whole whose tags make no sense isn't one (read_song_tags()). */
static unsigned int check_failures;

static void check_failed(void)
{
    check_failures++;
}

/* The parsers' judgement of the files two lists leave out: the unreadable
   songs the library check remembers (unreadable_key()) and the files whose
   reading never ended (TAGCACHE_FILE_SKIPPED, scan_skips_write()). A
   parser's change rarely makes such a file readable, so a firmware's
   update keeps both lists, each file in them until it changes. Bump this
   by hand with a change to the parsers meant to read such files: neither
   list made before stands then, and the next scans read each of their
   files once again. */
#define UNREADABLE_PARSERS 2

#if defined(TAGCACHE_FINGERPRINT) \
    && ((CONFIG_PLATFORM & PLATFORM_NATIVE) || defined(SIMULATOR))
/* the file layer tells a song's reads failed from its tags not making
   sense, and how many bytes its parse read (file_watch_reads()) */
#define TAGCACHE_READ_WATCH
/* Songs whose reads all succeeded, one cut short only by the file's end
   aside, and whose tags still couldn't be made out: the same at the next
   check, while the file is as it is. The fingerprint holds each by its
   key, of its path, size and FAT time (unreadable_key()), as it holds
   every file it sums by those alone: a file changed in place with all
   three kept is the check's own boundary, for a damaged song as for a good
   one, so a good copy put in its place with the same name, size and time
   stays out until it changes. A scan, of an import or a check, doesn't
   parse one of them again while its file has the name, size and time the
   list has (unreadable_as_before()), whatever the firmware: an MP3 without
   a frame took a million reads of a byte, 18 s on an iPod Video, at each
   scan. Nothing of them is read for the decision to skip a check, whose
   sums of the files have their names, sizes and times. As many as
   UNREADABLE_MAX, the first the check's walk meets, are remembered; more
   are parsed again at each check that runs, but don't keep its
   fingerprint from being saved, so a boot with nothing changed parses
   none. Named, as many as UNREADABLE_NAMES_BYTES let, for a user to find.
   Counted from each check's start, as check_failures. */
#define UNREADABLE_MAX 1024
/* The lines naming them, each check, in bytes: all of health.log's notes
   until the next flush share 4 KB (health_log.c), and the check's own lines
   after these need room. A line's words and numbers are at most
   UNREADABLE_LINE_WORDS bytes; a longer path than UNREADABLE_PATH_SHOWN
   shows its end, so that its file's name is seen, and the line stays within
   health_note()'s 256 bytes. */
#define UNREADABLE_NAMES_BYTES 1024
#define UNREADABLE_LINE_WORDS 112
#define UNREADABLE_PATH_SHOWN 128
static unsigned int check_unreadable;  /* all met, remembered or not */
static unsigned int unreadable_named;  /* of those, named */
static unsigned int unreadable_names_bytes; /* the lines', at most */
/* The check's, by their keys, in the order its walk met them: saved after
   the fingerprint's record in FP_FILE, so that file is at most
   UNREADABLE_MAX * 8 bytes past it, 8 KB */
static uint64_t unreadable[UNREADABLE_MAX];
static unsigned int unreadable_kept;   /* in unreadable[] */
/* the bytes this check's parses of those read: none for one not parsed
   again (the RockWheel app's parser, health.rs, reads "with ... bytes") */
static uint64_t unreadable_bytes;
static struct file_range song_range[FILE_WATCH_RANGES]; /* the last parse's */
/* Those the saved fingerprint lists, by their keys, read from it as a scan
   starts (unreadable_known_load()); and how many the scan didn't parse
   again. With unreadable[], 16 KB of static memory: a scan's lookups and
   the save allocate nothing. */
static uint64_t unreadable_known[UNREADABLE_MAX];
static unsigned int unreadable_known_count, unreadable_skipped;
static bool unreadable_known_load(void);
static bool unreadable_as_before(const char *path, uint64_t hash, off_t size,
                                 unsigned long mtime);

/* A song's key in the list: a 64-bit FNV-1a sum of its path's hash
   (itunesdb_path_hash()), size and FAT time as the scan had them
   (add_tagcache()), and UNREADABLE_PARSERS */
static uint64_t unreadable_key(uint64_t hash, off_t size, unsigned long mtime)
{
    const uint32_t words[5] = {
        (uint32_t)hash, (uint32_t)(hash >> 32), (uint32_t)size,
        (uint32_t)mtime, UNREADABLE_PARSERS
    };
    const unsigned char *p = (const unsigned char *)words;
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < sizeof(words); i++)
        h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

/* The list of the damaged files the library check leaves out, DAMAGED_FILE,
   for the RockWheel app to show them all, where health.log names only the
   first few at each check (UNREADABLE_NAMES_BYTES): the unreadable songs
   and the files the scan's guard leaves out, each as the check's walk
   meets it, every check meeting them all (a song already in the database
   keeps its old entry, but its changed file is met at every check).
   Made by the check alone (check_outside()), on the database thread,
   through a static 1 KB buffer to the file's ".tmp" (file_write.h); under
   its name only after a walk that went through, the one before kept after
   a walk cut short, and left as it is by a check skipped, as nothing it
   reads changed, and where no check runs (tagcache_check_sync(): Auto
   Update on, the database not in RAM, music playing), the list then maybe
   older than the files. None to list removes it; so does a write that
   failed, or too little room to begin it beside the library's own
   (tagcache_caches_floor_kb()), so that no list the check outdated stays
   for the checks skipped after it. FW_OPTIONAL: its failures, a full
   disk's too, never bring Not Enough Space; nothing of it changes the
   check's result or its fingerprint, which is saved after it, so that a
   reset between them has the next check write it again.
   The app reads it (health_log.h): change the format only with the app,
   and its version for a change an older reader would misread. Format 1,
   UTF-8, each line ending in an LF, its fields apart by a TAB:
       RockWheel damaged files  1  <rbversion>  <YYYY-MM-DD HH:MM:SS, or ->
       <kind>  <bytes>  <path>          each, in the walk's order
       more  <entries not listed>       past DAMAGED_BYTES_MAX only
       end  <unreadable>  <froze>       all the check met, listed or not
   kind "unreadable" (unreadable_add(), unreadable_as_before()) or "froze"
   (scan_guard_begin() leaving it out, add_tagcache()); bytes the size the
   walk had; the path from its volume's root as the computer shows it, the
   first volume's name taken off, another's kept. The path and the version
   as damaged_field() writes them. Readers skip kinds they don't know and
   ignore fields after these; a list without its end line isn't whole. */
#define DAMAGED_FILE      ROCKBOX_DIR "/damaged.txt"
#define DAMAGED_VERSION   1
#define DAMAGED_BYTES_MAX (64 * 1024) /* all of it, the end line too */
#define DAMAGED_ENDS      64          /* kept for the more and end lines */
enum { DAMAGED_UNREADABLE, DAMAGED_FROZE, DAMAGED_KINDS };
static const char *const damaged_kinds[DAMAGED_KINDS] = {
    "unreadable", "froze"
};
static char damaged_buf[1024];
static struct fw damaged_w;
static bool damaged_on;      /* from the check's damaged_begin() to its end */
static bool damaged_opened;  /* damaged_w, at the first one met */
static bool damaged_tried;   /* to begin it */
static bool damaged_full;    /* past DAMAGED_BYTES_MAX: the rest counted */
static const char *damaged_why; /* not written: why, else NULL */
static size_t damaged_bytes; /* put so far */
static unsigned int damaged_count[DAMAGED_KINDS], damaged_more;

static void damaged_begin(void)
{
    damaged_on = true;
    damaged_opened = damaged_tried = damaged_full = false;
    damaged_why = NULL;
    damaged_bytes = 0;
    damaged_more = 0;
    memset(damaged_count, 0, sizeof(damaged_count));
}

/* The length of the well-formed UTF-8 character at s, 0 for a byte to
   escape: a control byte, DEL, a backslash, or one of no such character
   (a stray continuation, an overlong form, a surrogate, past U+10FFFF, one
   cut short) */
static size_t damaged_char(const unsigned char *s)
{
    const unsigned char c = s[0];
    if (c >= 0x20 && c < 0x7f)
        return c != '\\';
    unsigned char lo = 0x80, hi = 0xbf;
    size_t n;
    if (c >= 0xc2 && c <= 0xdf)
        n = 2;
    else if (c >= 0xe0 && c <= 0xef)
    {
        n = 3;
        if (c == 0xe0)
            lo = 0xa0;
        else if (c == 0xed)
            hi = 0x9f;
    }
    else if (c >= 0xf0 && c <= 0xf4)
    {
        n = 4;
        if (c == 0xf0)
            lo = 0x90;
        else if (c == 0xf4)
            hi = 0x8f;
    }
    else
        return 0;
    /* none read past the string's end, whose 0 continues nothing */
    if (s[1] < lo || s[1] > hi)
        return 0;
    for (size_t i = 2; i < n; i++)
    {
        if ((s[i] & 0xc0) != 0x80)
            return 0;
    }
    return n;
}

/* s as a field of the list, put to it if put, else only measured: its
   bytes, those damaged_char() refuses as "\\", "\t", "\n", "\r", or "\x"
   and two lowercase hex digits; so the file is always valid UTF-8 and no
   field holds a TAB or an LF. Its length either way. */
static size_t damaged_field(const char *s, bool put)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p = (const unsigned char *)s;
    size_t len = 0;
    while (*p)
    {
        /* those as they are in one put, a path most often all of it */
        const unsigned char *run = p;
        size_t n;
        while (*p && (n = damaged_char(p)) > 0)
            p += n;
        len += p - run;
        if (put && p > run)
            fw_put(&damaged_w, run, p - run);
        if (!*p)
            break;
        const unsigned char c = *p++;
        char esc[4] = { '\\', 'x', hex[c >> 4], hex[c & 0xf] };
        size_t e = 4;
        if (c == '\\' || c == '\t' || c == '\n' || c == '\r')
        {
            esc[1] = c == '\\' ? '\\' : c == '\t' ? 't' : c == '\n' ? 'n' : 'r';
            e = 2;
        }
        len += e;
        if (put)
            fw_put(&damaged_w, esc, e);
    }
    return len;
}

/* The list's ".tmp" opened and its first line put, at the first one the
   check meets: false, with damaged_why, where it can't be */
static bool damaged_start(void)
{
    damaged_tried = true;
    sector_t free_kb = 0;
    volume_size(IF_MV(0,) NULL, &free_kb);
    if (free_kb < DAMAGED_BYTES_MAX / 1024 + 1 + tagcache_caches_floor_kb())
    {
        damaged_why = "no room";
        return false;
    }
    damaged_opened = true;
    if (!fw_open(&damaged_w, DAMAGED_FILE, FW_OPTIONAL, damaged_buf,
                 sizeof(damaged_buf)))
    {
        damaged_why = "not opened";
        return false;
    }
    char head[96];
    int n = snprintf(head, sizeof(head), "RockWheel damaged files\t%d\t",
                     DAMAGED_VERSION);
    fw_put(&damaged_w, head, n);
    damaged_bytes = n + damaged_field(rbversion, true);
    const struct tm *tm = get_time();
    if (valid_time(tm))
        n = snprintf(head, sizeof(head), "\t%04d-%02d-%02d %02d:%02d:%02d\n",
                     tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                     tm->tm_hour, tm->tm_min, tm->tm_sec);
    else
        n = snprintf(head, sizeof(head), "\t-\n");
    fw_put(&damaged_w, head, n);
    damaged_bytes += n;
    return true;
}

/* One the check meets, of a kind, of the size its walk had, at path */
static void damaged_note(int kind, off_t size, const char *path)
{
    if (!damaged_on)
        return;
    damaged_count[kind]++;
    if (damaged_why || (!damaged_tried && !damaged_start()))
        return;
    if (damaged_full)
    {
        damaged_more++;
        return;
    }
#ifdef HAVE_MULTIVOLUME
    /* without the first volume's name, which the walk's roots made of "/"
       have (do_tagcache_build()): the simulator's in its volume-root mode
       alone, its "/" else being the root's own */
#ifdef SIMULATOR
    if (sim_root_is_volume())
#endif
    {
        const char *rest;
        if (path_strip_volume(path, &rest, false) == 0)
            path = rest;
    }
#endif
    char num[24];
    const int n = snprintf(num, sizeof(num), "\t%lu\t", (unsigned long)size);
    const size_t kind_len = strlen(damaged_kinds[kind]);
    const size_t len = kind_len + n + damaged_field(path, false) + 1;
    /* the rest after the first that doesn't fit, so those listed are the
       first the walk met */
    if (damaged_bytes + len > DAMAGED_BYTES_MAX - DAMAGED_ENDS)
    {
        damaged_full = true;
        damaged_more++;
        return;
    }
    fw_put(&damaged_w, damaged_kinds[kind], kind_len);
    fw_put(&damaged_w, num, n);
    damaged_field(path, true);
    fw_put(&damaged_w, "\n", 1);
    damaged_bytes += len;
    if (!damaged_w.ok)
        damaged_why = "a write failed";
}

/* At the check's end, whole if its walk went through: the list, with all
   it met, under its name; with none met, or not written, the one there
   removed. A walk cut short leaves the one there, its own ".tmp" removed. */
static void damaged_end(bool whole)
{
    if (!damaged_on)
        return;
    damaged_on = false;
    const unsigned int unreadable = damaged_count[DAMAGED_UNREADABLE];
    const unsigned int froze = damaged_count[DAMAGED_FROZE];
    bool placed = false;
    if (whole && (unreadable || froze) && !damaged_why)
    {
        char tail[64];
        int n = 0;
        if (damaged_more)
            n = snprintf(tail, sizeof(tail), "more\t%u\n", damaged_more);
        n += snprintf(tail + n, sizeof(tail) - n, "end\t%u\t%u\n", unreadable,
                      froze);
        fw_put(&damaged_w, tail, n);
        placed = fw_close(&damaged_w, true);
        if (!placed)
            damaged_why = "a write failed";
    }
    else if (damaged_opened)
        fw_close(&damaged_w, false);
    else if (whole)
        fw_place(DAMAGED_FILE, FW_OPTIONAL, false); /* a ".tmp" a reset left */
    if (!whole || placed)
        return;
    remove(DAMAGED_FILE);
    if (damaged_why)
        health_note("library check: the damaged files' list not written (%s)",
                    damaged_why);
}

/* The part of `path` a line names it by, *cut "..." where its start is left
   out: all of a short one; else its last UNREADABLE_PATH_SHOWN bytes, from
   a '/' among them or, with none, from a character's first byte */
static const char *path_shown(const char *path, const char **cut)
{
    const size_t len = strlen(path);
    const char *shown = path;
    *cut = "";
    if (len > UNREADABLE_PATH_SHOWN)
    {
        shown = path + len - UNREADABLE_PATH_SHOWN;
        const char *slash = strchr(shown, '/');
        if (slash)
            shown = slash;
        else
            while ((*shown & 0xc0) == 0x80)
                shown++;
        *cut = "...";
    }
    return shown;
}

/* path_shown()'s; NULL where this check's lines have taken their room
   (UNREADABLE_NAMES_BYTES), and the line isn't written */
static const char *unreadable_name(const char *path, const char **cut)
{
    const char *shown = path_shown(path, cut);
    const size_t line = UNREADABLE_LINE_WORDS + strlen(*cut) + strlen(shown);
    if (unreadable_names_bytes + line > UNREADABLE_NAMES_BYTES)
        return NULL;
    unreadable_names_bytes += line;
    return shown;
}

/* A key kept in unreadable[] while there is room, with the bytes its
   parse read now; what says which */
static void unreadable_keep(uint64_t key, uint32_t bytes, const char **what)
{
    if (unreadable_kept >= UNREADABLE_MAX)
        *what = "past those remembered"; /* check_unreadable counts it */
    else
    {
        unreadable[unreadable_kept++] = key;
        unreadable_bytes += bytes;
        *what = "remembered";
    }
}

/* A song unreadable as it is, whose parse read the ranges in song_range[],
   of the size and time the scan had (add_tagcache()): kept in unreadable[]
   by its key while there is room, and named with what became of it. False
   where it couldn't be told, as a later check could. */
static bool unreadable_add(int fd, const char *path, int ranges,
                           off_t scan_size, unsigned long scan_mtime)
{
    const off_t size = ffilesize(fd);
    const char *cut, *name;
    if (size < 0)
    {
        if ((name = unreadable_name(path, &cut)))
            health_note("library check: an unreadable song's size not read:"
                        " %s%s", cut, name);
        return false;
    }
    uint32_t bytes = 0; /* apart, in a file's 32-bit range */
    for (int r = 0; r < ranges; r++)
        bytes += song_range[r].end - song_range[r].start;
    const char *what;
    unreadable_keep(unreadable_key(itunesdb_path_hash(path), scan_size,
                                   scan_mtime), bytes, &what);
    check_unreadable++;
    damaged_note(DAMAGED_UNREADABLE, scan_size, path);
    if ((name = unreadable_name(path, &cut)))
    {
        unreadable_named++;
        health_note("library check: an unreadable song of %ld bytes, %lu"
                    " read, %s: %s%s", (long)size, (unsigned long)bytes, what,
                    cut, name);
    }
    return true;
}

#ifdef HAVE_SYNCED_MENU_COVERS
/* The reads of this event's scan that failed where songs of the last sync
   may be behind them, kept as the database had them, of their files before
   it (itunesdb_covers_old_lag()): in Finder's folder, but for the file of
   a song iTunesDB doesn't list; and a root's listing cut short before
   Finder's folder was met in it. The sum of their paths' hashes, which the
   same failures at another scan give again, and the first one's path as
   path_shown() has it. Reset at each queue event. */
static struct {
    unsigned int count;
    uint64_t sum;
    char first[UNREADABLE_PATH_SHOWN + sizeof("...")];
} synced_failed;

/* Finder's folder, or a path in it */
static bool finder_path(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    return !strncasecmp(path, "/iPod_Control", 13)
           && IS_COMP_TERMINATOR(path[13]);
}

static void synced_failed_add(const char *path)
{
    synced_failed.sum += itunesdb_path_hash(path);
    if (synced_failed.count++ == 0)
    {
        const char *cut;
        const char *shown = path_shown(path, &cut);
        snprintf(synced_failed.first, sizeof(synced_failed.first), "%s%s",
                 cut, shown);
    }
}

/* a failed read of a folder, of a song's entry, or of a song's file */
static void synced_failed_at(const char *path, bool file)
{
    if (finder_path(path)
        && !(file && itunesdb_not_listed(itunesdb_path_hash(path))))
        synced_failed_add(path);
}

/* the import's: 0 for none */
static uint64_t synced_failed_sum(void)
{
    if (!synced_failed.count)
        return 0;
    return synced_failed.sum ? synced_failed.sum : 1;
}
#endif /* HAVE_SYNCED_MENU_COVERS */

/* A song's tags read through its own descriptor, its reads watched: false
   for none, with a failure (check_failed()) where the file couldn't be
   opened or a read of it failed, as a later check could get through; else
   the song is unreadable as it is (unreadable_add()), of the size and time
   the scan had */
static bool read_song_tags(struct mp3entry *id3, const char *path, int afmt,
                           int flags, off_t size, unsigned long mtime)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        check_failed();
#ifdef HAVE_SYNCED_MENU_COVERS
        synced_failed_at(path, true);
#endif
        return false;
    }
    file_watch_reads(fd);
    const bool got = get_metadata_afmt(id3, fd, path, afmt, flags);
    bool failed = file_watched_reads_failed();
    const int ranges = file_watched_ranges(song_range);
    file_watch_reads(-1);
    /* the check's, whose fingerprint they go into: an import's scan
       leaves them out for the check after it */
    if (!got && !failed && scan_outside)
        failed = !unreadable_add(fd, path, ranges, size, mtime);
    close(fd);
    if (got)
        return true;
    if (failed)
    {
        check_failed();
#ifdef HAVE_SYNCED_MENU_COVERS
        synced_failed_at(path, true);
#endif
    }
    return false;
}
#endif

static void scan_put(const void *data, size_t len)
{
    if (!scan_failed && !tagfile_wbuf_put(cachefd, data, len))
        scan_write_failed();
}

/* A scan's file's data synced before the header that counts it goes over
   the one at the start: the sync of a header written after the data reached
   the disk with the header's sector before the file's new size, and a reset
   between them left a header counting more than the file held. Flushed out
   of the drive's write cache too, which keeps no order of its own. */
static bool scan_sync(int fd)
{
#if !defined(__PCTOOL__) && !defined(PLUGIN)
    if (fsync(fd) < 0)
        return false;
#ifdef HAVE_STORAGE_FLUSH
    storage_flush();
#endif
    return true;
#else
    (void)fd;
    return true;
#endif
}

static int total_entry_count = 0;
static int data_size = 0;
static int processed_dir_count;

/* Thread safe locking */
static volatile int write_lock;
static volatile int read_lock;
#if !defined(PLUGIN) && !defined(__PCTOOL__)
static void command_queue_write(bool keep);
static void run_command_queue(bool force);
#endif

static bool delete_entry(long idx_id);
static bool delete_entry_in(long idx_id, int masterfd, long count, int *fds,
                            bool sweep_after);
static void sweep_unused_tags(int masterfd, long count, int *fds);
static const char *sweep_unused_tags_in(int masterfd, long count, int *fds,
                                        int32_t *room, long room_count);
/* the entries that aren't deleted, -1 until they have been counted */
static int song_count = -1;
/* tagcache_numbering(): raised under the queue's lock, with nothing between
   that yields, as the playback's id3s and the queue take the new numbers */
static long entries_numbering;
#ifndef __PCTOOL__
static int boot_commitid; /* tagcache_boot_commitid() */
#endif
#ifdef TAGCACHE_COMPACT
/* the deleted entries in the master file, -1 until counted */
static long dead_entries = -1;
/* TAGCACHE_FILE_DEAD */
struct dead_mark {
    int32_t magic;
    int32_t commitid; /* the master's it counts */
    int32_t entries;
    int32_t dead;
    int32_t refused;  /* kept by its commit (compact_refused) */
};
static struct dead_mark dead_written; /* as last read or written */
static void compact_and_reload(void);
#endif

static inline void str_setlen(char *buf, size_t len)
{
    buf[len] = '\0';
}

const char* tagcache_tag_to_str(int tag)
{
    return tags_str[tag];
}

#ifdef TAGCACHE_SUPPORT_FOREIGN_ENDIAN
static void swap_tagfile_entry(struct tagfile_entry *buf)
{
    if (tc_stat.econ)
    {
        buf->tag_length = swap32(buf->tag_length);
        buf->idx_id = swap32(buf->idx_id);
    }
}

static void swap_index_entry(struct index_entry *buf)
{
    if (tc_stat.econ)
    {
        for (int i = 0; i < TAG_COUNT; ++i)
            buf->tag_seek[i] = swap32(buf->tag_seek[i]);
        buf->flag = swap32(buf->flag);
    }
}

static void swap_tagcache_header(struct tagcache_header *buf)
{
    if (tc_stat.econ)
    {
        buf->magic = swap32(buf->magic);
        buf->datasize = swap32(buf->datasize);
        buf->entry_count = swap32(buf->entry_count);
    }
}

static void swap_master_header(struct master_header *buf)
{
    if (tc_stat.econ)
    {
        swap_tagcache_header(&buf->tch);
        buf->serial = swap32(buf->serial);
        buf->commitid = swap32(buf->commitid);
        buf->dirty = swap32(buf->dirty);
        buf->header_size = swap32(buf->header_size);
        buf->entry_size = swap32(buf->entry_size);
    }
}
#else
static void swap_tagfile_entry(struct tagfile_entry *buf) { (void)buf; }
static void swap_index_entry(struct index_entry *buf) { (void)buf; }
static void swap_tagcache_header(struct tagcache_header *buf) { (void)buf; }
static void swap_master_header(struct master_header *buf) { (void)buf; }
#endif

static ssize_t read_tagfile_entry(int fd, struct tagfile_entry *buf)
{
    ssize_t ret = read(fd, buf, sizeof(*buf));
    if (ret == sizeof(*buf) && tc_stat.econ)
        swap_tagfile_entry(buf);

    return ret;
}

enum e_read_errors {
    e_SUCCESS = 0,
    e_SUCCESS_LEN_ZERO = 1,
    e_ENTRY_SIZEMISMATCH,
    e_TAG_TOOLONG,
    e_TAG_SIZEMISMATCH
};

static enum e_read_errors
read_tagfile_entry_and_tag(int fd, struct tagfile_entry *tfe,
                           char* buf, int bufsz)
{
    if (read_tagfile_entry(fd, tfe) != sizeof(struct tagfile_entry))
        return e_ENTRY_SIZEMISMATCH;

    /* a damaged file's negative length too: it wrote before buf */
    long tag_length = tfe->tag_length;
    if ((unsigned long)tag_length >= (unsigned long)bufsz)
        return e_TAG_TOOLONG;

    if (tag_length > 0 && read(fd, buf, tag_length) != tag_length)
        return e_TAG_SIZEMISMATCH;

    str_setlen(buf, tag_length);
    return (tag_length > 0 && *buf) ? e_SUCCESS : e_SUCCESS_LEN_ZERO;
}

static ssize_t read_index_entries(int fd, struct index_entry *buf, size_t count)
{
    ssize_t ret = read(fd, buf, sizeof(*buf) * count);
    for (ssize_t i = 0; i < ret; i += sizeof(*buf))
        swap_index_entry(buf++);

    return ret;
}

static ssize_t write_index_entries(int fd, struct index_entry *buf, size_t count)
{
#ifdef TAGCACHE_SUPPORT_FOREIGN_ENDIAN
    /* one at a time only when they are to be swapped: a write() costs about
       as much for one as for all of them */
    if (tc_stat.econ)
    {
        ssize_t ret = 0;
        for (; count > 0; count--)
        {
            struct index_entry e = *buf++;
            swap_index_entry(&e);

            ssize_t rc = write(fd, &e, sizeof(e));
            if (rc < 0)
                return rc;
            ret += rc;
        }

        return ret;
    }
#endif
    return write(fd, buf, sizeof(*buf) * count);
}

static ssize_t read_tagcache_header(int fd, struct tagcache_header *buf)
{
    ssize_t ret = read(fd, buf, sizeof(*buf));
    if (ret == sizeof(*buf))
        swap_tagcache_header(buf);

    return ret;
}

static ssize_t write_tagcache_header(int fd, struct tagcache_header *buf)
{
    struct tagcache_header e = *buf;
    swap_tagcache_header(&e);
    return write(fd, &e, sizeof(e));
}

static ssize_t read_master_header(int fd, struct master_header *buf)
{
    ssize_t ret = read(fd, buf, sizeof(*buf));
    if (ret == sizeof(*buf))
        swap_master_header(buf);

    return ret;
}

static ssize_t write_master_header(int fd, struct master_header *buf)
{
    struct master_header e = *buf;
    swap_master_header(&e);
    return write(fd, &e, sizeof(e));
}

/*
 * open_db_fd and remove_db_file are noinline to minimize stack usage
 */
static int NO_INLINE open_db_fd(const char* filename, int mode)
{
    char buf[MAX_PATH];

    if(mode & O_CREAT)
    {
        if (mkdir(tc_stat.db_path) < 0 && errno != EEXIST)
            return -1;
    }

    return open_pathfmt(buf, sizeof(buf), mode, "%s/%s",
                        tc_stat.db_path, filename);
}

static int NO_INLINE remove_db_file(const char* filename)
{
    char buf[MAX_PATH];

    snprintf(buf, sizeof(buf), "%s/%s",
             tc_stat.db_path, filename);

    return remove(buf);
}

/* over the file named to, if there is one */
static int NO_INLINE rename_db_file(const char *from, const char *to)
{
    char frompath[MAX_PATH], topath[MAX_PATH];

    snprintf(frompath, sizeof(frompath), "%s/%s", tc_stat.db_path, from);
    snprintf(topath, sizeof(topath), "%s/%s", tc_stat.db_path, to);

    return rename(frompath, topath);
}

/* the scan's files for the commit: its new entries, and their Sort fields */
static void remove_scan_files(void)
{
    /* the list first: one left alone would be taken by the next commit's
       file, a sort's, for its own (commit_replaced()) */
    remove_db_file(TAGCACHE_FILE_REPLACED);
    remove_db_file(TAGCACHE_FILE_TEMP);
#ifdef TAGCACHE_SORT_FIELDS
    remove_db_file(TAGCACHE_FILE_SORT_SCAN);
#endif
}

#if !defined(__PCTOOL__) && !defined(PLUGIN)
static bool room_for(unsigned long need_kb)
{
    sector_t free_kb = 0;
    volume_size(IF_MV(0,) NULL, &free_kb);
    if (free_kb >= need_kb)
        return true;
    logf("no room: %lu KB free, %lu KB needed", (unsigned long)free_kb,
         need_kb);
    health_note("library update stopped: no room, %lu KB free, %lu KB needed",
                (unsigned long)free_kb, need_kb);
    no_space = true;
    return false;
}

static off_t db_file_size(const char *name)
{
    const int fd = open_db_fd(name, O_RDONLY);
    if (fd < 0)
        return 0;
    const off_t size = ffilesize(fd);
    close(fd);
    return size;
}

/* KB of the database's files: at least what a commit writes anew beside
   them */
static unsigned long db_files_kb(void)
{
    char name[32];
    off_t size = db_file_size(TAGCACHE_FILE_MASTER);
#ifdef TAGCACHE_SORT_FIELDS
    size += db_file_size(TAGCACHE_FILE_SORT);
#endif
    for (int i = 0; i < TAG_COUNT; i++)
    {
        if (TAGCACHE_IS_NUMERIC(i))
            continue;
        snprintf(name, sizeof(name), TAGCACHE_FILE_INDEX, i);
        size += db_file_size(name);
    }
    return size / 1024;
}

/* the larger of the commit's new files (at most the old ones and the new
   entries) and the files made after it, as Play Counts' stamp and Search's
   names (a quarter KB a song; a seventh measured with 13k) */
static bool commit_room(int tmpfd, long new_entries)
{
    const unsigned long songs = new_entries
        + db_file_size(TAGCACHE_FILE_MASTER) / sizeof(struct index_entry);
    /* the files opened once: MAX() over the call would open them twice */
    const unsigned long files_kb = db_files_kb() + ffilesize(tmpfd) / 1024;
    return room_for(MAX(files_kb, songs / 4) + 1024);
}
#else
#define room_for(need_kb) true
#define commit_room(tmpfd, new_entries) true
#endif

static int open_tag_fd(struct tagcache_header *hdr, int tag, bool write)
{
    int fd;
    char fname[MAX_PATH];

    if (TAGCACHE_IS_NUMERIC(tag) || tag < 0 || tag >= TAG_COUNT)
        return -1;

    fd = open_pathfmt(fname, sizeof(fname),
                      write ? O_RDWR : O_RDONLY, "%s/" TAGCACHE_FILE_INDEX,
                      tc_stat.db_path, tag);
    if (fd < 0)
    {
        logf("%s failed: tag=%d write=%d file= " TAGCACHE_FILE_INDEX,
             __func__, tag, write, tag);
        tc_stat.ready = false;
        return fd;
    }

    /* Check the header. */
    if (read_tagcache_header(fd, hdr) != sizeof(struct tagcache_header) ||
        hdr->magic != TAGCACHE_MAGIC)
    {
        logf("header error");
        tc_stat.ready = false;
        close(fd);
        return -2;
    }

    return fd;
}

static int open_master_fd(struct master_header *hdr, bool write)
{
    int fd;
    int rc;

    fd = open_db_fd(TAGCACHE_FILE_MASTER, write ? O_RDWR : O_RDONLY);
    if (fd < 0)
    {
        logf("master file open failed for R/W");
        tc_stat.ready = false;
        return fd;
    }

    rc = read(fd, hdr, sizeof(struct master_header));
    if (rc != sizeof(struct master_header))
    {
        logf("master file read failed");
        close(fd);
        return -1;
    }

    /* Tagcache files can have either endianness. A device will always
     * create files in its native endianness, but we accept non-native
     * endian files for compatibility reasons. */
    if (hdr->tch.magic == TAGCACHE_MAGIC)
        tc_stat.econ = false;
#ifdef TAGCACHE_SUPPORT_FOREIGN_ENDIAN
    else if (hdr->tch.magic == swap32(TAGCACHE_MAGIC))
    {
        tc_stat.econ = true;
        swap_master_header(hdr);
    }
#endif
    else
    {
        logf("master file bad magic: %08lx\n", (unsigned long)hdr->tch.magic);
        close(fd);
        return -2;
    }

    return fd;
}

static void remove_files(void)
{
    int i;
    char buf[MAX_PATH];
    const int bufsz = sizeof(buf);
    logf("%s", __func__);

    tc_stat.ready = false;
    tc_stat.ramcache = false;
    tc_stat.econ = false;
#if !defined(__PCTOOL__) && !defined(PLUGIN)
    itunesdb_forget_state();
    /* and what's made from it */
    music_search_forget();
#endif
    remove_db_file(TAGCACHE_FILE_MASTER);
    for (i = 0; i < TAG_COUNT; i++)
    {
        if (TAGCACHE_IS_NUMERIC(i))
            continue;

        snprintf(buf, bufsz, "%s/" TAGCACHE_FILE_INDEX,
                 tc_stat.db_path, i);
        remove(buf);
    }
    /* and the pass owed over its strings */
    remove_db_file(TAGCACHE_FILE_SWEEP);
#ifdef TAGCACHE_COMPACT
    remove_db_file(TAGCACHE_FILE_DEAD);
    dead_entries = 0;
    memset(&dead_written, 0, sizeof(dead_written));
#endif
}

static bool check_all_headers(void)
{
    struct master_header myhdr;
    struct tagcache_header tch;
    int tag;
    int fd;

    if ( (fd = open_master_fd(&myhdr, false)) < 0)
        return false;

    close(fd);
    if (myhdr.dirty)
    {
        logf("tagcache is dirty!");
        return false;
    }

    memcpy(&current_tcmh, &myhdr, sizeof(struct master_header));

    for (tag = 0; tag < TAG_COUNT; tag++)
    {
        if (TAGCACHE_IS_NUMERIC(tag))
            continue;

        if ( (fd = open_tag_fd(&tch, tag, false)) < 0)
            return false;

        close(fd);
    }

    return true;
}

static bool update_master_header(void)
{
    struct master_header myhdr;
    int fd;

    if (!tc_stat.ready)
        return false;

    if ( (fd = open_master_fd(&myhdr, true)) < 0)
        return false;

    myhdr.serial = current_tcmh.serial;
    myhdr.commitid = current_tcmh.commitid;
    myhdr.dirty = current_tcmh.dirty;

    /* Write it back */
    lseek(fd, 0, SEEK_SET);
    write_master_header(fd, &myhdr);
    close(fd);

    return true;
}

#if !defined(PLUGIN)
#ifndef __PCTOOL__
/* The power thread's broadcasts, for which this thread has no case, let go.
   A scan, check or commit reads no event for minutes, and a full queue
   drops its oldest event, which may be a command or USB's. Safe from any
   thread: only those three ids go, never USB's, SYS_POWEROFF's or
   SYS_REBOOT's (the power class's 0 and 4), nor a command. */
static void drop_power_news(void)
{
    while (queue_peek_ex(&tagcache_queue, NULL, QPEEK_REMOVE_EVENTS,
                         QPEEK_FILTER2(SYS_CHARGER_CONNECTED,
                                       SYS_BATTERY_UPDATE)))
        ;
}

static bool do_timed_yield(void)
{
    /* Sorting can lock up for quite a while, so yield occasionally: each tick,
       as the UI waits for it meanwhile, a wheel's step 40 ms at HZ/25 */
    static long wakeup_tick = 0;
    if (TIME_AFTER(current_tick, wakeup_tick))
    {
        drop_power_news();
        yield();
        wakeup_tick = current_tick; /* the next one */
        return true;
    }
    return false;
}
#endif /* __PCTOOL__ */

#ifndef __PCTOOL__
/* main() goes on to take memory once the database is initialized: the menus',
   the playlist's, the audio buffer and the theme. A commit's buffer, all that
   is left and locked, waits for that: with only a few songs a first boot's
   import had committed by the time of tagtree_init(), which got nothing and
   panicked. */
static volatile bool boot_done = false;

void tagcache_boot_done(void)
{
    boot_done = true;
}
#endif

static void allocate_tempbuf(void)
{
    /* Yeah, malloc would be really nice now :) */
    size_t size;
    tempbuf_size = 0;

#ifdef __PCTOOL__
    size = 32*1024*1024;
    tempbuf = malloc(size);
    if (tempbuf)
        tempbuf_size = size;
#else /* !__PCTOOL__ */
    /* before it, a commit is at init, which main() waits for */
    while (tc_stat.initialized && !boot_done)
        sleep(HZ/50);
    /* before the allocation, whose shrink callbacks yield: a start of the
       music meanwhile would make the audio buffer again as it is given up */
    tempbuf_core_held = true;
    /* Need to pass dummy ops to prevent the buffer being moved
     * out from under us, since we yield during the tagcache commit. */
    tempbuf_handle = core_alloc_maximum(&size, &buflib_ops_locked);
    if (tempbuf_handle > 0)
    {
        tempbuf = core_get_data(tempbuf_handle);
        tempbuf_size = size;
    }
    else
        tempbuf_core_held = false;
#endif /* __PCTOOL__ */

}

static void free_tempbuf(void)
{
    if (tempbuf_size == 0)
        return ;

#ifdef __PCTOOL__
    free(tempbuf);
#else
    tempbuf_handle = core_free(tempbuf_handle);
    tempbuf_core_held = false;
#endif
    tempbuf = NULL;
    tempbuf_size = 0;
}

#ifndef __PCTOOL__
bool tagcache_commit_holds_memory(void)
{
    return tempbuf_core_held;
}

/* Database entries by a hash of their file's path, sorted, for a binary
 * search: while the database is built, and while it is in memory. Without
 * them a file is looked up by walking every entry, and by reading the
 * filename file through when that fails, which is a second or more on the
 * iPod and holds up playback. */
struct path_name {
    uint64_t hash;
    long idx_id;
    uint32_t mtime;     /* of the entry, in the table of a scan */
};

static int cmp_path_name(const void *a, const void *b)
{
    uint64_t x = ((const struct path_name *)a)->hash;
    uint64_t y = ((const struct path_name *)b)->hash;
    return (x > y) - (x < y);
}

/* The tables sorted by their keys' bytes (radix_sort.h), a few passes over
   them whether the keys are hashes or numbers below the count: by hash, by
   entry, and by the place each had, kept in its mtime meanwhile, which puts
   a table back as it was for qsort() when two keys are equal, as for a path
   twice in a damaged database: qsort()'s order of the two is what the
   lookups find. As qsort_yielding(), the other threads let run. */
static void names_sort_yield(void)
{
    do_timed_yield();
}
#define KEY_NAME_HASH(e) ((e).hash)
#define KEY_NAME_IDX(e) ((uint64_t)(uint32_t)(e).idx_id)
#define KEY_NAME_PLACE(e) ((uint64_t)(e).mtime)
RADIX_SORT(sort_names_hash, struct path_name, KEY_NAME_HASH, names_sort_yield)
RADIX_SORT(sort_names_idx, struct path_name, KEY_NAME_IDX, names_sort_yield)
RADIX_SORT(sort_names_place, struct path_name, KEY_NAME_PLACE, names_sort_yield)


/* where the hash is among count names, or -1 */
static long find_hash(const struct path_name *names, long count, uint64_t hash)
{
    long lo = 0, hi = count - 1;
    while (lo <= hi)
    {
        long mid = (lo + hi) / 2;
        if (names[mid].hash == hash)
            return mid;
        else if (names[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

/* the entry of the file of this path hash, or -1 */
static long find_path_hash(int handle, long count, uint64_t hash,
                           uint32_t *mtime)
{
    if (handle <= 0)
        return -1;
    struct path_name *names = core_get_data_pinned(handle);
    long found = -1;
    const long at = find_hash(names, count, hash);
    if (at >= 0)
    {
        found = names[at].idx_id;
        if (mtime)
            *mtime = names[at].mtime;
    }
    core_put_data_pinned(names);
    return found;
}

/* the changes to places, plays and marks since boot */
static long states_generation;
#endif /* !__PCTOOL__ */

#ifdef HAVE_TC_RAMCACHE
/* tagcache_entries_generation(): raised after the last change of each, as
   a pass that read before it began again sees */
static unsigned long entries_generation = 1;

static void entries_changed(void)
{
    if (++entries_generation == 0)
        entries_generation = 1;
}
#endif

#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__)
/* the files of the database in memory, filled as it is loaded */
static int ram_names_handle;
static long ram_names_count, ram_names_capacity;
static bool ram_names_overflow; /* then the slow ways are used */

/* And their paths, which are otherwise built from the dircache or read
 * from the disk for each file: Shuffle Songs, a list played and Play
 * Counts take them all. The offsets are by entry, then come the paths; an
 * offset is one past the path's, 0 for none. */
static int ram_paths_handle;
static long ram_paths_count;
static size_t ram_paths_size, ram_paths_used;
static bool ram_paths_whole; /* none left out for room */

/* the genre last asked about, and the kind it makes a track: most tracks have
   the genre of the one before */
static int32_t kind_genre_seek = -1;
static uint8_t kind_genre;

static void free_ram_names(void)
{
    ram_paths_whole = false;
    if (ram_names_handle > 0)
        core_free(ram_names_handle);
    ram_names_handle = 0;
    ram_names_count = ram_names_capacity = 0;
    ram_names_overflow = false;
    if (ram_paths_handle > 0)
        core_free(ram_paths_handle);
    ram_paths_handle = 0;
    ram_paths_count = 0;
    ram_paths_size = ram_paths_used = 0;
}

/* Room for the names and paths of count files, or the names alone without
   paths, kept for the loads after, as an update's, while it's as big. Taken
   while music played, it made the music stop and start again as its buffer
   gave the room up: then there's none, and the dircache finds the files
   instead. */
static void ram_names_alloc(long count, size_t paths_size, bool paths)
{
    kind_genre_seek = -1; /* of the database before */
    if (ram_names_handle > 0 && ram_names_capacity >= count
        && (paths ? ram_paths_handle > 0 && ram_paths_count >= count
                    && ram_paths_size >= paths_size
                  : ram_paths_handle <= 0))
    {
        ram_names_count = 0;
        ram_names_overflow = false;
        ram_paths_used = 0;
        ram_paths_whole = paths;
        if (paths)
            memset(core_get_data(ram_paths_handle), 0,
                   ram_paths_count * sizeof(uint32_t));
        return;
    }
    free_ram_names();
    if (count <= 0)
        return;
    const size_t need = count * sizeof(struct path_name)
                        + (paths ? count * sizeof(uint32_t) + paths_size : 0);
    if ((audio_status() & AUDIO_STATUS_PLAY) && core_allocatable() < need)
        return;

    ram_names_capacity = count;
    ram_names_handle = core_alloc(count * sizeof(struct path_name));
    if (ram_names_handle <= 0)
        ram_names_handle = ram_names_capacity = 0;
    if (!paths)
        return;

    /* the paths take at most what the filename file has */
    ram_paths_count = count;
    ram_paths_size = paths_size;
    ram_paths_handle = core_alloc(count * sizeof(uint32_t) + paths_size);
    if (ram_paths_handle > 0)
    {
        memset(core_get_data(ram_paths_handle), 0, count * sizeof(uint32_t));
        ram_paths_whole = true;
    }
    else
        ram_paths_handle = ram_paths_count = ram_paths_size = 0;
}

/* the filename file's size of its paths, for ram_names_alloc */
static size_t ram_paths_needed(void)
{
    struct tagcache_header tch;
    int fd = open_tag_fd(&tch, tag_filename, false);
    if (fd < 0)
        return 0;
    close(fd);
    return tch.datasize;
}

/* with the kind, for a file outside Finder's folder: the check of those after
   USB passes over the others without a look at their paths */
#define RAM_KIND_OUTSIDE 0x80
/* and a podcast's or a book's mark, not played, as the flags have it
   (ITUNESDB_UNPLAYED): changed here as it changes there */
#define RAM_KIND_UNPLAYED 0x40
/* The same bit of a track without such a mark (not RAM_KIND_MARKED), as
   only music is asked: of a song part of a compilation, its album artist
   given, iTunesDB's mark for a song in Finder's folder, the file's tags' for
   another (FLAG_ALBUMARTIST) */
#define RAM_KIND_ALBUMARTIST 0x40
/* the kind is iTunesDB's: only such a track has a mark there */
#define RAM_KIND_MARKED 0x20
/* part of a compilation: iTunesDB's mark for a song in Finder's folder, the
   file's tags' for another (FLAG_COMPILATION) */
#define RAM_KIND_COMPILATION 0x10
/* and of an album that is one, of its name and album artist, as a song of
   music of it is marked: what Music lists by (compilation_albums) */
#define RAM_KIND_ALBUM_COMPILATION 0x08
/* and of one none of whose songs has its album artist given: a name's such
   albums are one (tag_virt_compilation 2) */
#define RAM_KIND_ALBUM_MERGED 0x04
#define RAM_KIND_MASK 0x03

/* The kinds, a byte an entry, at the end of the database's own memory
   (allocate_tagcache()): there whenever the database is. In the room of its
   paths they were gone with it when music playing left it none, and Music's
   lists and the songs' count go by them. */
static long ram_kinds_count;

static uint8_t *ram_kinds(void)
{
    return (uint8_t *)tcramcache.hdr + tc_stat.ramcache_allocated
           - ram_kinds_count;
}

/* Before the kinds, a bit for each 8 bytes of the names' files of the tags
   Music lists by: set where a name starts that a song of music has (a name's
   entry is over 8 bytes). The tags' bits one after another, as far in as
   their last names; the room is for all the database's data, so it fits.
   Then the artists' tags again, the names a song of music has that isn't
   part of a compilation, for Artists while Music has Compilations: in the
   room the files of the names not marked leave, the paths' and the titles',
   or else not marked, and Artists searches for them. */
static const int music_tags[] = {
    tag_artist, tag_album, tag_genre, tag_composer, tag_albumartist,
    tag_virt_canonicalartist,
    /* off compilations, from MUSIC_TAGS_SOLO on */
    tag_albumartist, tag_virt_canonicalartist
};
#define MUSIC_TAGS_SOLO 6
static long music_names_room;                     /* bytes, 0 for none */
static int32_t music_names_at[ARRAYLEN(music_tags)]; /* -1 not marked */
static int32_t music_names_bytes[ARRAYLEN(music_tags)];
/* the songs of music that are part of a compilation, -1 until counted, and
   a hash of which they are and which of them have their album artist given */
static long compilation_songs = -1;
static uint32_t compilations_hash;
/* The songs' albums' marks (RAM_KIND_ALBUM_COMPILATION) are of the kinds as
   they are, which Music then goes by, rather than by each song's; set by
   the table of albums (album_years.c), gone as the kinds are made again.
   And a hash of the songs they mark */
static bool compilation_albums;
static uint32_t compilation_albums_hash;

/* a song is part of a compilation, as Music has it, by its album's mark:
   tag_virt_compilation's value */
static int ram_compilation(long idx_id);
static uint8_t *ram_kinds_byte(long idx_id);

static uint8_t *music_names(void)
{
    return ram_kinds() - music_names_room;
}

static void music_names_make(void)
{
    int32_t last[ARRAYLEN(music_tags)];
    for (size_t t = 0; t < ARRAYLEN(music_tags); t++)
    {
        music_names_at[t] = -1;
        last[t] = -1;
    }
    compilation_songs = -1;
    if (!tc_stat.ramcache || !tcramcache.hdr || ram_kinds_count <= 0)
        return;
    const long count = MIN(current_tcmh.tch.entry_count, ram_kinds_count);
    long compilations = 0;
    uint32_t hash = 2166136261u;
    for (long i = 0; i < count; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        if (idx->flag & FLAG_DELETED)
            continue;
        for (size_t t = 0; t < ARRAYLEN(music_tags); t++)
            last[t] = MAX(last[t], idx->tag_seek[music_tags[t]]);
        /* of music: a podcast or a book isn't one, as Compilations has it */
        const uint8_t kind = ram_kinds()[i];
        if ((kind & (RAM_KIND_COMPILATION | RAM_KIND_MASK))
            == RAM_KIND_COMPILATION)
        {
            compilations++;
            hash = (hash ^ ((uint32_t)i * 2
                            + !!(kind & RAM_KIND_ALBUMARTIST))) * 16777619u;
        }
    }
    compilation_songs = compilations;
    compilations_hash = hash;
    if (music_names_room <= 0)
        return;
    long at = 0;
    for (size_t t = 0; t < ARRAYLEN(music_tags); t++)
    {
        const long bytes = (last[t] >> 6) + 2;
        if (at + bytes > music_names_room)
            break; /* the tags after it stay unmarked */
        music_names_at[t] = at;
        music_names_bytes[t] = bytes;
        at += bytes;
    }
    uint8_t *bits = music_names();
    memset(bits, 0, at);
    for (long i = 0; i < count; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        const uint8_t kind = ram_kinds()[i];
        if ((idx->flag & FLAG_DELETED) || (kind & RAM_KIND_MASK))
            continue;
        const bool compilation = ram_compilation(i);
        for (size_t t = 0; t < ARRAYLEN(music_tags); t++)
        {
            const int32_t seek = idx->tag_seek[music_tags[t]];
            if (seek >= 0 && music_names_at[t] >= 0
                && (t < MUSIC_TAGS_SOLO || !compilation))
                bits[music_names_at[t] + (seek >> 6)] |= 1 << ((seek >> 3) & 7);
        }
    }
}

/* the tag's marks, of all music or of that off compilations: -1 if not
   marked */
static int music_tag(int tag, bool solo)
{
    for (size_t t = solo ? MUSIC_TAGS_SOLO : 0;
         t < (solo ? ARRAYLEN(music_tags) : MUSIC_TAGS_SOLO); t++)
    {
        if (music_tags[t] == tag)
            return music_names_at[t] >= 0 ? (int)t : -1;
    }
    return -1;
}

bool tagcache_names_marked(int tag, bool solo)
{
    return tc_stat.ready && tc_stat.ramcache && tcramcache.hdr
           && music_tag(tag, solo) >= 0;
}

bool tagcache_name_has_music(int tag, int32_t seek, bool solo)
{
    if (!tagcache_names_marked(tag, solo) || seek < 0)
        return true;
    /* past the last name a live song has, none has it */
    const int t = music_tag(tag, solo);
    if ((seek >> 6) >= music_names_bytes[t])
        return false;
    return music_names()[music_names_at[t] + (seek >> 6)]
           & (1 << ((seek >> 3) & 7));
}

long tagcache_compilation_songs(void)
{
    return tc_stat.ready && tc_stat.ramcache && tcramcache.hdr
           ? MAX(compilation_songs, 0) : 0;
}

uint32_t tagcache_compilation_songs_hash(void)
{
    return tagcache_compilation_songs() > 0 ? compilations_hash : 0;
}

uint32_t tagcache_compilations_hash(void)
{
    const uint32_t songs = tagcache_compilation_songs_hash();
    return songs && compilation_albums ? songs ^ compilation_albums_hash
                                       : songs;
}

/* the albums' marks, none until the table of albums sets them */
static void compilation_albums_forget(void)
{
    compilation_albums = false;
    for (long i = 0; tcramcache.hdr && i < ram_kinds_count; i++)
        ram_kinds()[i] &= ~(RAM_KIND_ALBUM_COMPILATION | RAM_KIND_ALBUM_MERGED);
}

void tagcache_compilation_albums_begin(void)
{
    if (tc_stat.ramcache && tcramcache.hdr)
        compilation_albums_forget();
    compilation_albums_hash = 2166136261u;
}

void tagcache_compilation_album_song(int idx_id, bool merged)
{
    uint8_t *kind = ram_kinds_byte(idx_id);
    if (!kind)
        return;
    *kind |= RAM_KIND_ALBUM_COMPILATION | (merged ? RAM_KIND_ALBUM_MERGED : 0);
    compilation_albums_hash = (compilation_albums_hash
                               ^ ((uint32_t)idx_id * 2 + merged)) * 16777619u;
}

bool tagcache_compilation_albums_ready(void)
{
    return compilation_albums || !tagcache_compilation_songs_hash();
}

void tagcache_compilation_albums_done(void)
{
    if (!tc_stat.ramcache || !tcramcache.hdr)
        return;
    compilation_albums = true;
    /* Artists' marks, by the albums' */
    music_names_make();
    states_generation++;
}

/* The kind of a track iTunesDB doesn't call a podcast or a book, as Podcasts
   and Audiobooks of tagnavi.config list it: a book by .m4b or its genre, a
   podcast by its genre; and one outside Finder's folder by a folder named
   Audiobooks or Podcasts on its way. From memory: no file is read. */
static int unsynced_kind(long idx_id, const char *path, bool outside)
{
    const size_t len = strlen(path);
    if (len > 4 && !strcasecmp(path + len - 4, ".m4b"))
        return 2;
    const int32_t seek = tcramcache.hdr && tcramcache.hdr->tags[tag_genre]
                         ? tcramcache.hdr->indices[idx_id].tag_seek[tag_genre]
                         : -1;
    if (seek >= 0 && seek != kind_genre_seek)
    {
        const char *genre = ((const struct tagfile_entry *)
                             &tcramcache.hdr->tags[tag_genre][seek])->tag_data;
        kind_genre_seek = seek;
        kind_genre = !strcasecmp(genre, "Audiobook")
                     || !strcasecmp(genre, "Audiobooks") ? 2
                     : !strcasecmp(genre, "Podcast") ? 1 : 0;
    }
    if (seek >= 0 && kind_genre)
        return kind_genre;
    if (!outside)
        return 0;
    return strcasestr(path, "/Audiobooks/") ? 2
           : strcasestr(path, "/Podcasts/") ? 1 : 0;
}

/* an entry's kinds byte, by its path and the flags of its hash; a song in
   Finder's folder is part of a compilation, and has its album artist given,
   as iTunes has it now, though the file's tags may say otherwise, another
   as its tags were scanned */
static uint8_t ram_kind_of(long idx_id, const char *path, uint64_t hash)
{
    const unsigned flags = itunesdb_hash_flags(hash);
    const bool outside = !itunesdb_synced_path(path);
    const int synced = (flags & ITUNESDB_AUDIOBOOK) ? 2
                       : (flags & ITUNESDB_PODCAST) ? 1 : 0;
    const int32_t flag = tcramcache.hdr->indices[idx_id].flag;
    const bool compilation = outside ? (flag & FLAG_COMPILATION) != 0
                                     : (flags & ITUNESDB_COMPILATION) != 0;
    const bool albumartist = compilation
        && (outside ? (flag & FLAG_ALBUMARTIST) != 0
                    : (flags & ITUNESDB_ALBUMARTIST) != 0);
    return (synced ? synced | RAM_KIND_MARKED
                       | ((flags & ITUNESDB_UNPLAYED) ? RAM_KIND_UNPLAYED : 0)
                   : unsynced_kind(idx_id, path, outside)
                       | (albumartist ? RAM_KIND_ALBUMARTIST : 0))
           | (outside ? RAM_KIND_OUTSIDE : 0)
           | (compilation ? RAM_KIND_COMPILATION : 0);
}

static void ram_path_add(long idx_id, const char *path, uint64_t hash)
{
    if (tcramcache.hdr && idx_id >= 0 && idx_id < ram_kinds_count)
        ram_kinds()[idx_id] = ram_kind_of(idx_id, path, hash);
    if (ram_paths_handle <= 0 || idx_id < 0 || idx_id >= ram_paths_count)
        return;
    char *base = core_get_data(ram_paths_handle);
    uint32_t *offsets = (uint32_t *)base;
    char *pool = (char *)(offsets + ram_paths_count);
    size_t len = strlen(path) + 1;
    if (ram_paths_used + len <= ram_paths_size)
    {
        memcpy(pool + ram_paths_used, path, len);
        offsets[idx_id] = ram_paths_used + 1;
        ram_paths_used += len;
    }
    else
        ram_paths_whole = false;
}

/* The kinds again from the flags an import has just written, for a database
   that stays in memory: a sync that adds or removes no file makes no commit,
   and the marks on the screen were those before it */
static void ram_kinds_refresh(void)
{
#ifdef HAVE_DIRCACHE
    static char buf[MAX_PATH];
#endif
    if (!tc_stat.ramcache || ram_kinds_count <= 0)
        return;
    /* made again: the albums' marks with the table of albums after it */
    compilation_albums = false;
    /* each file's path from those in memory, or else from the dircache */
    const char *base = ram_paths_handle > 0
                       ? core_get_data_pinned(ram_paths_handle) : NULL;
    const uint32_t *offsets = (const uint32_t *)base;
    const char *pool = (const char *)(offsets + ram_paths_count);
    for (long i = 0; i < ram_kinds_count && i < current_tcmh.tch.entry_count; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        const char *path = NULL;
        if (idx->flag & FLAG_DELETED)
            ;
        else if (base && i < ram_paths_count && offsets[i])
            path = pool + offsets[i] - 1;
#ifdef HAVE_DIRCACHE
        else if ((idx->flag & FLAG_DIRCACHE)
                 && dircache_get_fileref_path(&tcrc_dcfrefs[i], buf,
                                              sizeof(buf)) >= 0)
            path = buf;
#endif
        if (path)
            ram_kinds()[i] = ram_kind_of(i, path, itunesdb_path_hash(path));
        if ((i & 1023) == 1023)
        {
            entries_changed();
            yield();
        }
    }
    if (base)
        core_put_data_pinned((void *)base);
    entries_changed();
    music_names_make();
    states_generation++;
    song_count = -1;
}

/* the index of the entry in memory idx points at, or -1 */
static long ram_entry_id(const struct index_entry *idx)
{
    if (!tc_stat.ramcache || !tcramcache.hdr || idx < tcramcache.hdr->indices
        || idx >= tcramcache.hdr->indices + current_tcmh.tch.entry_count)
        return -1;
    return idx - tcramcache.hdr->indices;
}

/* the paths of all the entries in memory, as loaded */
static bool ram_paths_all(void)
{
    return tc_stat.ramcache && ram_paths_handle > 0 && ram_paths_whole
           && !ram_names_overflow /* nor their paths added */
           && ram_paths_count >= current_tcmh.tch.entry_count;
}

/* the path of the entry into buf, from memory */
static bool ram_path(long idx_id, char *buf, size_t size)
{
    if (!tc_stat.ramcache || ram_paths_handle <= 0
        || idx_id < 0 || idx_id >= ram_paths_count)
        return false;
    const char *base = core_get_data_pinned(ram_paths_handle);
    const uint32_t *offsets = (const uint32_t *)base;
    const char *pool = base + ram_paths_count * sizeof(uint32_t);
    uint32_t off = offsets[idx_id];
    bool ok = off > 0 && strmemccpy(buf, pool + off - 1, size) != NULL;
    core_put_data_pinned((void *)base);
    return ok;
}

int tagcache_entry_path(int idx_id, int commitid, char *buf, size_t size)
{
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr
        || commitid != current_tcmh.commitid || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count
        || (tcramcache.hdr->indices[idx_id].flag & FLAG_DELETED)
        || !ram_path(idx_id, buf, size))
        return -1;
    return strlen(buf);
}

static int ram_kind(long idx_id)
{
    if (!tc_stat.ramcache || !tcramcache.hdr
        || idx_id < 0 || idx_id >= ram_kinds_count)
        return 0;
    return ram_kinds()[idx_id] & RAM_KIND_MASK;
}

static int ram_compilation(long idx_id)
{
    if (!tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= ram_kinds_count)
        return 0;
    const uint8_t kind = ram_kinds()[idx_id];
    /* until the albums' marks are set, by the song's own */
    if (compilation_albums)
        return !(kind & RAM_KIND_ALBUM_COMPILATION) ? 0
               : (kind & RAM_KIND_ALBUM_MERGED) ? 2 : 1;
    return !(kind & RAM_KIND_COMPILATION) ? 0
           : (kind & (RAM_KIND_MARKED | RAM_KIND_ALBUMARTIST))
             == RAM_KIND_ALBUMARTIST ? 1 : 2;
}

/* the entry's kinds byte in memory, to read or change; NULL without it */
static uint8_t *ram_kinds_byte(long idx_id)
{
    if (!tc_stat.ramcache || !tcramcache.hdr
        || idx_id < 0 || idx_id >= ram_kinds_count)
        return NULL;
    return ram_kinds() + idx_id;
}
#endif

#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
/* find the ramcache entry corresponding to the file indicated by
 * filename and dc (it's corresponding dircache id); hash, its path's
 * (itunesdb_path_hash()) if the caller has it, else NULL */
static long find_entry_ram_hash(const char *filename, const uint64_t *hash)
{
    static long last_pos = 0;
    struct dircache_fileref dcfref;

    /* Check if tagcache is loaded into ram. */
    if (!tc_stat.ramcache
        || global_settings.tagcache_ram != TAGCACHE_RAM_ON)
        return -1;
    const unsigned int generation = ramcache_generation;

#ifndef __PCTOOL__
    if (ram_names_handle > 0)
    {
        long idx_id = find_path_hash(ram_names_handle, ram_names_count,
                                     hash ? *hash : itunesdb_path_hash(filename),
                                     NULL);
        if (idx_id >= 0 && idx_id < current_tcmh.tch.entry_count
            && !(tcramcache.hdr->indices[idx_id].flag & FLAG_DELETED))
            return idx_id;
        return -1;
    }
#endif

    if (dircache_search(DCS_CACHED_PATH | DCS_UPDATE_FILEREF, &dcfref,
                        filename) <= 0)
    {
        logf("tagcache: file not found.");
        return -1;
    }

    /* Search references */
    int end_pos = current_tcmh.tch.entry_count;
    /* from a call before a reload whose database has fewer entries */
    if (last_pos > end_pos)
        last_pos = 0;
    while (1)
    {
        for (int i = last_pos; i < end_pos; i++)
        {
            do_timed_yield();
            /* not held by a search: let go meanwhile, as an import's
               want of memory or a commit takes it, and maybe loaded again */
            if (!tc_stat.ramcache || ramcache_generation != generation)
                return -1;

            if (!(tcramcache.hdr->indices[i].flag & FLAG_DIRCACHE))
                continue;

            int cmp = dircache_fileref_cmp(&tcrc_dcfrefs[i], &dcfref);
            if (cmp < 3)
                continue;

            last_pos = MAX(0, i - 3);
            return i;
        }

        if (last_pos == 0)
        {
            last_pos = MAX(0, end_pos - 3);
            break;
        }

        end_pos = last_pos;
        last_pos = 0;
    }

    return -1;
}

static long find_entry_ram(const char *filename)
{
    return find_entry_ram_hash(filename, NULL);
}
#endif /* defined (HAVE_TC_RAMCACHE) && defined (HAVE_DIRCACHE) */

/* The next character of a path as find_entry_disk() compares them, after
   the one before it, last, '\0' at its end: as itunesdb_path_hash() takes
   them, which the lookups in memory compare (tagcache_find_entry()), ASCII's
   case folded and a separator doubled left out, as the browser gives one
   ("/Playlists//X"). Its own, as itunesdb.c isn't in the database tool. */
static unsigned char path_char_next(const char **s, unsigned char *last)
{
    while (**s)
    {
        unsigned char c = *(*s)++;
        const bool doubled = c == PATH_SEPCH && *last == PATH_SEPCH;
        *last = c;
        if (doubled)
            continue;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        return c;
    }
    return '\0';
}

/* a path past its volume, as itunesdb_path_hash() takes it: on the iPod
   the database's files have it ("/<HDD0>/Music/..."), a Playlists line
   hasn't */
static const char *path_past_volume(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    return path;
}

/* whether two paths are of the same file, as itunesdb_path_hash() has them */
static bool same_file_path(const char *a, const char *b)
{
    a = path_past_volume(a);
    b = path_past_volume(b);
    unsigned char last_a = '\0', last_b = '\0';
    while (true)
    {
        const unsigned char c = path_char_next(&a, &last_a);
        if (c != path_char_next(&b, &last_b))
            return false;
        if (c == '\0')
            return true;
    }
}

/* how many characters of a path same_file_path() compares */
static long same_file_path_length(const char *path)
{
    path = path_past_volume(path);
    unsigned char last = '\0';
    long n = 0;
    while (path_char_next(&path, &last) != '\0')
        n++;
    return n;
}

static long find_entry_disk(const char *filename_raw, bool localfd)
{
    struct tagfile_entry tfe;
    struct tagcache_header tch;
    static long last_pos = -1;
    long pos_history[POS_HISTORY_COUNT];
    unsigned int pos_history_idx = 0;
    unsigned int i;

    char buf[TAGCACHE_BUFSZ];
    const long bufsz = sizeof(buf);

    int fd;
    int pos = -1;
    long idx = -1;

    bool found = false;

    const char *filename = filename_raw;

#ifdef APPLICATION
    char pathbuf[PATH_MAX]; /* Note: Don't use MAX_PATH here, it's too small */
    if (realpath(filename, pathbuf) == pathbuf)
        filename = pathbuf;
#endif /* APPLICATION */

    if (!tc_stat.ready)
        return -2;

    fd = filenametag_fd;
    if (fd < 0 || localfd)
    {
        last_pos = -1;
        if ( (fd = open_tag_fd(&tch, tag_filename, false)) < 0)
            return -1;
    }

    check_again:

    if (last_pos > 0) /* pos gets cached to prevent reading from beginning */
        pos = lseek(fd, last_pos, SEEK_SET);
    else /* start back at beginning */
        pos = lseek(fd, sizeof(struct tagcache_header), SEEK_SET);

    /* an entry has its path as the scan wrote it, its separators single,
       with its volume or not (on the iPod "/<HDD0>/Music/..."): as long as
       the asked one's as same_file_path() compares it, or longer by a
       volume's "/<...>" at most */
    const long tag_length = same_file_path_length(filename) + 1; /* include NULL */
#ifdef HAVE_MULTIVOLUME
    const long tag_length_max = tag_length + 1 + VOL_MAX_LEN;
#else
    const long tag_length_max = tag_length;
#endif

    if (tag_length < bufsz)
    {
        while (true)
        {
            for (i = pos_history_idx-1; i < pos_history_idx; i--)
                pos_history[i+1] = pos_history[i];
            pos_history[0] = pos;

            if (read_tagfile_entry(fd, &tfe) != sizeof(struct tagfile_entry))
            {
                logf("size mismatch find entry");
                break;
            }
            /* the end, as a short read: a damaged file's length of -8
               read the same entry again for good */
            else if (tfe.tag_length <= 0)
            {
                logf("bad length find entry");
                break;
            }
            else
            {
                pos += sizeof(struct tagfile_entry) + tfe.tag_length;
                /* don't read the entry unless its length can match */
                if (tfe.tag_length >= tag_length
                    && tfe.tag_length <= tag_length_max
                    && tfe.tag_length <= bufsz)
                {
                    if(read(fd, buf, tfe.tag_length) != tfe.tag_length)
                    {
                        logf("read error #2");
                        close(fd);
                        if (!localfd)
                            filenametag_fd = -1;
                        last_pos = -1;
                        return -3;
                    }
                    /* a removed file's name is blanked */
                    if (buf[0] != '\0' && memchr(buf, '\0', tfe.tag_length)
                        && same_file_path(filename, buf))
                    {
                        last_pos = pos_history[pos_history_idx];
                        found = true;
                        idx = tfe.idx_id;
                        break ;
                    }
                }
                else
                    lseek(fd, pos, SEEK_SET);

            }
        }
        if (pos_history_idx < POS_HISTORY_COUNT - 1)
            pos_history_idx++;
    }

    /* Not found? */
    if (!found)
    {
        if (last_pos > 0) /* start back at the beginning */
        {
            last_pos = -1;
            logf("seek again");
            goto check_again;
        }

        idx = -4;
    }

    if (fd != filenametag_fd || localfd)
        close(fd);

    return idx;
}

static int find_index(const char *filename)
{
    long idx_id = -1;

#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    idx_id = find_entry_ram(filename);
#if !defined(__PCTOOL__)
    /* what the table of the files doesn't have isn't in the database */
    if (tc_stat.ramcache && ram_names_handle > 0)
        return idx_id;
#endif
#endif

    if (idx_id < 0)
        idx_id = find_entry_disk(filename, true);

    return idx_id;
}

bool tagcache_find_index(struct tagcache_search *tcs, const char *filename)
{
    /* NOTE: on ret==true you need to call tagcache_search_finish(tcs) yourself */
    int idx_id;

    while (1)
    {
        if (!tc_stat.ready)
            return false;

        const long numbering = entries_numbering;
        idx_id = find_index(filename);
        if (idx_id < 0)
            return false;

        if (!tagcache_search(tcs, tag_filename))
            return false;
        /* the search waits for a commit, which may have numbered the
           entries anew since the file's was found */
        if (numbering == entries_numbering)
            break;
        tagcache_search_finish(tcs);
    }

    tcs->entry_count = 0;
    tcs->idx_id = idx_id;

    return true;
}

static bool get_index(int masterfd, int idxid,
                      struct index_entry *idx, bool use_ram)
{
    bool localfd = false;

    if (idxid < 0)
    {
        logf("Incorrect idxid: %d", idxid);
        return false;
    }

#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache && use_ram)
    {
        /* as a read of a place past the end of the file fails */
        if (idxid >= current_tcmh.tch.entry_count)
            return false;

        if (tcramcache.hdr->indices[idxid].flag & FLAG_DELETED)
            return false;

        *idx = tcramcache.hdr->indices[idxid];
        return true;
    }
#endif /* HAVE_TC_RAMCACHE */

    if (masterfd < 0)
    {
        struct master_header tcmh;

        localfd = true;
        masterfd = open_master_fd(&tcmh, false);
        if (masterfd < 0)
            return false;
    }

    lseek(masterfd, idxid * sizeof(struct index_entry)
          + sizeof(struct master_header), SEEK_SET);
    if (read_index_entries(masterfd, idx, 1) != sizeof(struct index_entry))
    {
        logf("read error #3");
        if (localfd)
            close(masterfd);

        return false;
    }

    if (localfd)
        close(masterfd);

    if (idx->flag & FLAG_DELETED)
        return false;

    return true;

    (void)use_ram;
}

#ifndef __PCTOOL__

static bool write_index(int masterfd, int idxid, struct index_entry *idx)
{
    /* We need to exclude all memory only flags & tags when writing to disk. */
    if (idx->flag & FLAG_DIRCACHE)
    {
        logf("memory only flags!");
        return false;
    }

#ifdef HAVE_TC_RAMCACHE
    /* Only update numeric data. Writing the whole index to RAM by memcpy
     * destroys dircache pointers!
     */
    if (tc_stat.ramcache)
    {
        struct index_entry *idx_ram = &tcramcache.hdr->indices[idxid];
        /* of what tagcache_entries_generation() covers, the numbers it's
           written with now and the deletion; a play's counts aren't */
        const bool changed = idx_ram->tag_seek[tag_discnumber]
                             != idx->tag_seek[tag_discnumber]
            || idx_ram->tag_seek[tag_tracknumber]
               != idx->tag_seek[tag_tracknumber]
            || ((idx_ram->flag ^ idx->flag) & FLAG_DELETED);

        for (int tag = 0; tag < TAG_COUNT; tag++)
        {
            if (TAGCACHE_IS_NUMERIC(tag))
            {
                idx_ram->tag_seek[tag] = idx->tag_seek[tag];
            }
        }

        /* Don't touch the dircache flag or attributes. */
        idx_ram->flag = (idx->flag & 0x0000ffff)
            | (idx_ram->flag & (0xffff0000 | FLAG_DIRCACHE));
        if (changed)
            entries_changed();
    }
#endif /* HAVE_TC_RAMCACHE */

    lseek(masterfd, idxid * sizeof(struct index_entry)
          + sizeof(struct master_header), SEEK_SET);
    if (write_index_entries(masterfd, idx, 1) != sizeof(struct index_entry))
    {
        logf("write error #3");
        logf("idxid: %d", idxid);
        return false;
    }

    return true;
}

#endif /* !__PCTOOL__ */

static bool open_files(struct tagcache_search *tcs, int tag)
{
    if (tcs->idxfd[tag] < 0)
    {
        char fname[MAX_PATH];
        tcs->idxfd[tag] = open_pathfmt(fname, sizeof(fname),
                                       O_RDONLY, "%s/" TAGCACHE_FILE_INDEX,
                                       tc_stat.db_path, tag);
        if (tcs->idxfd[tag] < 0)
        {
            logf("File not open!");
            return false;
        }
    }

    return true;
}

static bool retrieve(struct tagcache_search *tcs, int idx_id,
                     struct index_entry *idx, int tag, char *buf, long bufsz)
{
    bool success = false;
    bool is_basename = false;
    struct tagfile_entry tfe;
    long seek;

    if (tag == tag_virt_basename)
    {
        tag = tag_filename;
        is_basename = true;
    }

    if (TAGCACHE_IS_NUMERIC(tag))
        goto failure;

    seek = idx->tag_seek[tag];
    if (seek < 0)
    {
        logf("Retrieve failed");
        goto failure;
    }

#ifdef HAVE_TC_RAMCACHE
    if (tcs->ramsearch)
    {
#ifndef __PCTOOL__
        /* A clause in a search passes the entry in memory with an idx_id
           from before; tagcache_retrieve() a copy with the right one */
        if (ram_entry_id(idx) >= 0)
            idx_id = ram_entry_id(idx);
        if (tag == tag_filename && ram_path(idx_id, buf, bufsz))
            success = true;
        else
#endif
#ifdef HAVE_DIRCACHE
        if (tag == tag_filename && (idx->flag & FLAG_DIRCACHE))
        {
            if (dircache_get_fileref_path(&tcrc_dcfrefs[idx_id], buf, bufsz) >= 0)
                success = true;
        }
        else
#endif /* HAVE_DIRCACHE */
        if (tag != tag_filename)
        {
            struct tagfile_entry *ep =
                (struct tagfile_entry *)&tcramcache.hdr->tags[tag][seek];
            strmemccpy(buf, ep->tag_data, bufsz);
            success = true;
        }
    }
#endif /* HAVE_TC_RAMCACHE */

    if (!success && open_files(tcs, tag))
    {
        lseek(tcs->idxfd[tag], seek, SEEK_SET);
        switch (read_tagfile_entry_and_tag(tcs->idxfd[tag], &tfe, buf, bufsz))
        {
            case e_ENTRY_SIZEMISMATCH:
                logf("read error #5");
                break;
            case e_TAG_TOOLONG:
                logf("too long tag #5");
                break;
            case e_TAG_SIZEMISMATCH:
                logf("read error #6");
                break;
            default:
                logf("unknown_error");
                break;
            case e_SUCCESS_LEN_ZERO:
            case e_SUCCESS:
                success = true;
                break;
        }
    }

    if (success)
    {
        if (is_basename)
        {
            char* basename = strrchr(buf, '/');
            if (basename != NULL)
                memmove(buf, basename + 1, strlen(basename)); /* includes NULL */
        }
        return true;
    }

failure:
    str_setlen(buf, 0);
    return false;
}

#define COMMAND_QUEUE_IS_EMPTY (command_queue_ridx == command_queue_widx)

static long tc_find_tag(int tag, int idx_id, const struct index_entry *idx)
{
#ifndef __PCTOOL__
    if (! COMMAND_QUEUE_IS_EMPTY && TAGCACHE_IS_NUMERIC(tag))
    {
        /* Attempt to find tag data through store-to-load forwarding in
           command queue */
        long result = -1;

        mutex_lock(&command_queue_mutex);

        int ridx = command_queue_widx;

        while (ridx != command_queue_ridx)
        {
            if (--ridx < 0)
                ridx = TAGCACHE_COMMAND_QUEUE_LENGTH - 1;

            if (command_queue[ridx].command == CMD_UPDATE_NUMERIC
                && command_queue[ridx].idx_id == idx_id
                && command_queue[ridx].tag == tag)
            {
                result = command_queue[ridx].data;
                break;
            }
        }

        mutex_unlock(&command_queue_mutex);

        if (result >= 0)
        {
            logf("tc_find_tag: Recovered tag %d value %lX from write queue",
                 tag, (unsigned long) result);
            return result;
        }
    }
#else
    (void)idx_id;
#endif

    return idx->tag_seek[tag];
}

static inline long sec_in_ms(long ms)
{
    return (ms/1000) % 60;
}

static inline long min_in_ms(long ms)
{
    return (ms/1000) / 60;
}

static long check_virtual_tags(int tag, int idx_id,
                               const struct index_entry *idx)
{
    long data = 0;

    switch (tag)
    {
        case tag_virt_length_sec:
            data = sec_in_ms(tc_find_tag(tag_length, idx_id, idx));
            break;

        case tag_virt_length_min:
            data = min_in_ms(tc_find_tag(tag_length, idx_id, idx));
            break;

        case tag_virt_playtime_sec:
            data = sec_in_ms(tc_find_tag(tag_playtime, idx_id, idx));
            break;

        case tag_virt_playtime_min:
            data = min_in_ms(tc_find_tag(tag_playtime, idx_id, idx));
            break;

        case tag_virt_kind:
        case tag_virt_compilation:
#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__)
            /* a search in memory passes the entry, not its index */
            if (ram_entry_id(idx) >= 0)
                idx_id = ram_entry_id(idx);
            data = tag == tag_virt_kind ? ram_kind(idx_id)
                                        : ram_compilation(idx_id);
#endif
            break;

        case tag_virt_autoscore:
            if (tc_find_tag(tag_length, idx_id, idx) == 0
                || tc_find_tag(tag_playcount, idx_id, idx) == 0)
            {
                data = 0;
            }
            else
            {
                /* A straight calculus gives:
                     autoscore = 100 * playtime / length / playcout (1)
                   Now, consider the euclidian division of playtime by length:
                     playtime = alpha * length + beta
                   With:
                     0 <= beta < length
                   Now, (1) becomes:
                     autoscore = 100 * (alpha / playcout + beta / length / playcount)
                   Both terms should be small enough to avoid any overflow
                */
                long playtime = tc_find_tag(tag_playtime, idx_id, idx);
                long length = tc_find_tag(tag_length, idx_id, idx);
                long playcount = tc_find_tag(tag_playcount, idx_id, idx);
                data = 100 * (playtime / length) + (100 * (playtime % length)) / length;
                data /= playcount;
            }
            break;

        /* How many commits before the file has been added to the DB. */
        case tag_virt_entryage:
            data = current_tcmh.commitid
                   - tc_find_tag(tag_commitid, idx_id, idx) - 1;
            break;

        case tag_virt_basename:
            tag = tag_filename; /* return filename; caller handles basename */
            /* FALLTHRU */

        default:
            data = tc_find_tag(tag, idx_id, idx);
    }

    return data;
}

long tagcache_get_numeric(const struct tagcache_search *tcs, int tag)
{
    struct index_entry idx;

    if (!tc_stat.ready)
        return false;

    if (!TAGCACHE_IS_NUMERIC(tag))
        return -1;

    if (!get_index(tcs->masterfd, tcs->idx_id, &idx, true))
        return -2;

    return check_virtual_tags(tag, tcs->idx_id, &idx);
}

inline static bool str_ends_with(const char *str1, const char *str2)
{
    logf_clauses("%s %s %s", str1, __func__, str2);
    int str_len = strlen(str1);
    int clause_len = strlen(str2);

    if (clause_len > str_len)
        return false;

    return !strcasecmp(&str1[str_len - clause_len], str2);
}

inline static bool str_oneof(const char *str, const char *list)
{
    logf_clauses("%s %s %s", str, __func__, list);
    const char *sep;
    int l, len = strlen(str);

    while (*list)
    {
        sep = strchr(list, '|');
        l = sep ? (intptr_t)sep - (intptr_t)list : (int)strlen(list);
        if ((l==len) && !strncasecmp(str, list, len))
            return true;
        list += sep ? l + 1 : l;
    }

    return false;
}

inline static bool str_begins_ends_oneof(const char *str, const char *list, bool begins)
{
    logf_clauses("%s %s (%s) %s", str, __func__, begins ? "begins" : "ends", list);
    const char *sep;
    int l, p, len = strlen(str);

    while (*list)
    {
        sep = strchr(list, '|');
        l = sep ? (intptr_t)sep - (intptr_t)list : (int)strlen(list);
        p = begins ? 0 : len - l;
        if (l <= len && !strncasecmp(&str[p], list, l))
            return true;
        list += sep ? l + 1 : l;
    }

    return false;
}

inline static bool str_contains_oneof(const char *str, char *list)
{
    logf_clauses("%s %s %s", str, __func__, list);
	const char *sep;
	int l, len = strlen(str);
	
	while (*list)
	{
		sep = strchr(list, '|');
		l = sep ? (intptr_t)sep - (intptr_t)list : (int)strlen(list);
		list[l] = '\0';
		if (l <= len && strcasestr(str, list) != NULL) {
			if (sep) list[l] = '|';
			return true;
		}
		if (sep) list[l] = '|';
		list += sep ? l + 1 : l;
	}
	
	return false;
}

static bool check_against_clause(long numeric, const char *str,
                                 const struct tagcache_search_clause *clause)
{
    if (clause->numeric)
    {
        switch (clause->type)
        {
            case clause_is:
                return numeric == clause->numeric_data;
            case clause_is_not:
                return numeric != clause->numeric_data;
            case clause_gt:
                return numeric > clause->numeric_data;
            case clause_gteq:
                return numeric >= clause->numeric_data;
            case clause_lt:
                return numeric < clause->numeric_data;
            case clause_lteq:
                return numeric <= clause->numeric_data;
            default:
                logf("Incorrect numeric tag: %d", clause->type);
        }
    }
    else
    {
        switch (clause->type)
        {
            case clause_is:
                return !strcasecmp(clause->str, str);
            case clause_is_not:
                return strcasecmp(clause->str, str);
            case clause_gt:
                return 0>strcasecmp(clause->str, str);
            case clause_gteq:
                return 0>=strcasecmp(clause->str, str);
            case clause_lt:
                return 0<strcasecmp(clause->str, str);
            case clause_lteq:
                return 0<=strcasecmp(clause->str, str);
            case clause_contains:
                return (strcasestr(str, clause->str) != NULL);
            case clause_not_contains:
                return (strcasestr(str, clause->str) == NULL);
            case clause_begins_with:
                return (strcasestr(str, clause->str) == str);
            case clause_not_begins_with:
                return (strcasestr(str, clause->str) != str);
            case clause_ends_with:
                return str_ends_with(str, clause->str);
            case clause_not_ends_with:
                return !str_ends_with(str, clause->str);
            case clause_oneof:
                return str_oneof(str, clause->str);
            case clause_not_oneof:
                return !str_oneof(str, clause->str);
            case clause_ends_oneof:
                /* Fall-Through */
            case clause_begins_oneof:
                return str_begins_ends_oneof(str, clause->str,
                                             clause->type == clause_begins_oneof);
            case clause_not_ends_oneof:
                /* Fall-Through */
            case clause_not_begins_oneof:
                return !str_begins_ends_oneof(str, clause->str,
                                            clause->type == clause_not_begins_oneof);
			case clause_contains_oneof:
				return str_contains_oneof(str, clause->str);
			case clause_not_contains_oneof:
				return !str_contains_oneof(str, clause->str);
            default:
                logf("Incorrect tag: %d", clause->type);
        }
    }

    return false;
}

static bool check_clauses(struct tagcache_search *tcs,
                          struct index_entry *idx,
                          struct tagcache_search_clause **clauses, int count)
{
    int i;

    /* Go through all conditional clauses. */
    for (i = 0; i < count; i++)
    {
        int seek;
        char buf[256];
        const int bufsz = sizeof(buf);
        char *str = buf;
        struct tagcache_search_clause *clause = clauses[i];

        logf_clauses("%s clause %d %s %s [%ld] %s",
            "Checking",  i, tag_type_str[clause->type],
            tags_str[clause->tag],  clause->numeric_data,
            (clause->numeric || clause->str == NULL) ? "[NUMERIC?]" : clause->str);

        if (clause->type == clause_logical_or)
        {
            logf_clauses("Bailing");
            break; /* all conditions before logical-or satisfied --
                      stop processing clauses */
        }
        seek = check_virtual_tags(clause->tag, tcs->idx_id, idx);

#ifdef HAVE_TC_RAMCACHE
        if (tcs->ramsearch)
        {
            struct tagfile_entry *tfe;

            if (!TAGCACHE_IS_NUMERIC(clause->tag))
            {
                if (clause->tag == tag_filename
                    || clause->tag == tag_virt_basename)
                {
                    retrieve(tcs, tcs->idx_id, idx, clause->tag,
                             buf, bufsz);
                }
                else
                {
                    tfe = (struct tagfile_entry *)
                                        &tcramcache.hdr->tags[clause->tag][seek];
                    /* str points to movable data, but no locking required here,
                     * as no yield() is following */
                    str = tfe->tag_data;
                }
            }
        }
        else
#endif /* HAVE_TC_RAMCACHE */
        {
            struct tagfile_entry tfe;

            if (!TAGCACHE_IS_NUMERIC(clause->tag))
            {
                int tag = clause->tag;
                if (tag == tag_virt_basename)
                    tag = tag_filename;

                int fd = tcs->idxfd[tag];
                lseek(fd, seek, SEEK_SET);

                switch (read_tagfile_entry_and_tag(fd, &tfe, str, bufsz))
                {
                    case e_SUCCESS_LEN_ZERO: /* Check if entry has been deleted. */
                        return false;
                    case e_SUCCESS:
                        if (clause->tag == tag_virt_basename)
                        {
                            char *basename = strrchr(str, '/');
                            if (basename)
                                str = basename + 1;
                        }
                        break;
                    case e_ENTRY_SIZEMISMATCH:
                        logf("read error #15");
                        return false;
                    case e_TAG_TOOLONG:
                        logf("too long tag #6");
                        return false;
                    case e_TAG_SIZEMISMATCH:
                        logf("read error #16");
                        return false;
                    default:
                        logf("unknown_error");
                        break;;
                }
            }
        }

        if (!check_against_clause(seek, str, clause))
        {
            /* Clause failed -- try finding a logical-or clause */
            while (++i < count)
            {
                if (clauses[i]->type == clause_logical_or)
                    break;
            }

            if (i < count)        /* Found logical-or? */
                continue;         /* Check clauses after logical-or */

            return false;
        }

        logf_clauses("%s clause %d %s %s [%ld] %s",
            "Found",  i, tag_type_str[clause->type],
            tags_str[clause->tag],  clause->numeric_data,
            (clause->numeric || clause->str == NULL) ? "[NUMERIC?]" : clause->str);
    }

    return true;
}

bool tagcache_check_clauses(struct tagcache_search *tcs,
                            struct tagcache_search_clause **clause, int count)
{
    struct index_entry idx;

    if (count == 0)
        return true;

    if (!get_index(tcs->masterfd, tcs->idx_id, &idx, true))
        return false;

    return check_clauses(tcs, &idx, clause, count);
}

/* The names a search with tagcache_search_set_uniqbits() has given: a bit
   for each 8 bytes of the tag's file from the window's first seek
   (unique_list_count), as a name's entry is over 8 bytes, or for each of a
   numeric tag's values, in -unique_list_capacity bytes. A name outside the
   window is given each time. */
static bool add_uniqbits(struct tagcache_search *tcs, uint32_t seek)
{
    const uint32_t at = (seek - (uint32_t)tcs->unique_list_count)
                        >> (TAGCACHE_IS_NUMERIC(tcs->type) ? 0 : 3);
    if (at >= (uint32_t)-tcs->unique_list_capacity * 8u)
        return true;
    uint8_t *const byte = (uint8_t *)tcs->unique_list + (at >> 3);
    const uint8_t bit = 1u << (at & 7);
    if (*byte & bit)
        return false;
    *byte |= bit;
    return true;
}

static bool add_uniqbuf(struct tagcache_search *tcs, uint32_t id)
{
    int i;

    /* If uniq buffer is not defined we must return true for search to work. */
    if (tcs->unique_list == NULL || (!TAGCACHE_IS_UNIQUE(tcs->type)
                                     && !TAGCACHE_IS_NUMERIC(tcs->type)))
    {
        return true;
    }
    if (tcs->unique_list_capacity < 0)
        return add_uniqbits(tcs, id);

    for (i = 0; i < tcs->unique_list_count; i++)
    {
        /* Return false if entry is found. */
        if (tcs->unique_list[i] == id)
        {
            //logf("%d Exists @ %d", id, i);
            return false;
        }
    }

    if (tcs->unique_list_count < tcs->unique_list_capacity)
    {
        tcs->unique_list[i] = id;
        tcs->unique_list_count++;
    }

    return true;
}

static bool build_lookup_list(struct tagcache_search *tcs)
{
    struct index_entry entry;
    int i, j;

    tcs->seek_list_count = 0;

#ifdef HAVE_TC_RAMCACHE
    if (tcs->ramsearch)
    {
        tcrc_buffer_lock(); /* lock because below makes a pointer to movable data */

        for (i = tcs->seek_pos; i < current_tcmh.tch.entry_count; i++)
        {
            struct tagcache_seeklist_entry *seeklist;
            /* idx points to movable data, don't yield or reload */
            struct index_entry *idx = &tcramcache.hdr->indices[i];
            if (tcs->seek_list_count == SEEK_LIST_SIZE)
                break ;

            /* Skip deleted files. */
            if (idx->flag & FLAG_DELETED)
                continue;

            /* Go through all filters.. */
            for (j = 0; j < tcs->filter_count; j++)
            {
                if (idx->tag_seek[tcs->filter_tag[j]] != tcs->filter_seek[j])
                {
                    break ;
                }
            }

            if (j < tcs->filter_count)
                continue ;

            /* Check for conditions. */
            if (!check_clauses(tcs, idx, tcs->clause, tcs->clause_count))
                continue;
            if (tcs->match)
                tcs->match(idx->tag_seek, tcs->match_data);
            /* Add to the seek list if not already in uniq buffer (doesn't yield)*/
            if (!add_uniqbuf(tcs, idx->tag_seek[tcs->type]))
                continue;

            /* Lets add it. */
            seeklist = &tcs->seeklist[tcs->seek_list_count];
            seeklist->seek = idx->tag_seek[tcs->type];
            seeklist->flag = idx->flag;
            seeklist->idx_id = i;
            tcs->seek_list_count++;
        }

        tcrc_buffer_unlock();

        tcs->seek_pos = i;

        return tcs->seek_list_count > 0;
    }
#endif /* HAVE_TC_RAMCACHE */

    if (tcs->masterfd < 0)
    {
        struct master_header tcmh;
        tcs->masterfd = open_master_fd(&tcmh, false);
        if (tcs->masterfd < 0)
            return false;
    }

    lseek(tcs->masterfd, tcs->seek_pos * sizeof(struct index_entry) +
            sizeof(struct master_header), SEEK_SET);

    while (read_index_entries(tcs->masterfd, &entry, 1) == sizeof(struct index_entry))
    {
        struct tagcache_seeklist_entry *seeklist;

        if (tcs->seek_list_count == SEEK_LIST_SIZE)
            break ;

        i = tcs->seek_pos;
        tcs->seek_pos++;

        /* Check if entry has been deleted. */
        if (entry.flag & FLAG_DELETED)
            continue;

        /* Go through all filters.. */
        for (j = 0; j < tcs->filter_count; j++)
        {
            if (entry.tag_seek[tcs->filter_tag[j]] != tcs->filter_seek[j])
                break ;
        }

        if (j < tcs->filter_count)
            continue ;

        /* Check for conditions. */
        if (!check_clauses(tcs, &entry, tcs->clause, tcs->clause_count))
            continue;
        if (tcs->match)
            tcs->match(entry.tag_seek, tcs->match_data);

        /* Add to the seek list if not already in uniq buffer. */
        if (!add_uniqbuf(tcs, entry.tag_seek[tcs->type]))
            continue;

        /* Lets add it. */
        seeklist = &tcs->seeklist[tcs->seek_list_count];
        seeklist->seek = entry.tag_seek[tcs->type];
        seeklist->flag = entry.flag;
        seeklist->idx_id = i;
        tcs->seek_list_count++;

        yield();
    }

    return tcs->seek_list_count > 0;
}


bool tagcache_search(struct tagcache_search *tcs, int tag)
{
    /* NOTE: call tagcache_search_finish(&tcs) when finished or BAD things may happen (TM) */
    struct tagcache_header tag_hdr;
    struct master_header   master_hdr;
    int i;

    while (read_lock)
        sleep(1);

    memset(tcs, 0, sizeof(struct tagcache_search));
    if (tc_stat.commit_step > 0 || !tc_stat.ready)
        return false;

    tcs->position = sizeof(struct tagcache_header);
    tcs->type = tag;
    tcs->seek_pos = 0;
    tcs->list_position = 0;
    tcs->seek_list_count = 0;
    tcs->filter_count = 0;
    tcs->masterfd = -1;

    for (i = 0; i < TAG_COUNT; i++)
        tcs->idxfd[i] = -1;

#ifndef HAVE_TC_RAMCACHE
    tcs->ramsearch = false;
#else
    tcs->ramsearch = tc_stat.ramcache;
    if (tcs->ramsearch)
    {
        tcs->entry_count = tcramcache.hdr->entry_count[tcs->type];
    }
    else
#endif
    {
        /* Always open as R/W so we can pass tcs to functions that modify data also
         * without failing. */
        tcs->masterfd = open_master_fd(&master_hdr, true);
        if (tcs->masterfd < 0)
            return false;

        if (!TAGCACHE_IS_NUMERIC(tcs->type))
        {
            tcs->idxfd[tcs->type] = open_tag_fd(&tag_hdr, tcs->type, false);
            if (tcs->idxfd[tcs->type] < 0)
            {
                close(tcs->masterfd);
                tcs->masterfd = -1;
                return false;
            }

            tcs->entry_count = tag_hdr.entry_count;
        }
        else
        {
            tcs->entry_count = master_hdr.tch.entry_count;
        }
    }

    tcs->valid = true;
    tcs->initialized = true;
    write_lock++;

    return true;
}

void tagcache_search_set_match(struct tagcache_search *tcs,
                               void (*match)(const int32_t *tag_seek, void *data),
                               void *data)
{
    tcs->match = match;
    tcs->match_data = data;
}

void tagcache_search_set_uniqbuf(struct tagcache_search *tcs,
                                 void *buffer, long length)
{
    tcs->unique_list = (uint32_t *)buffer;
    tcs->unique_list_capacity = length / sizeof(*tcs->unique_list);
    tcs->unique_list_count = 0;
    memset(tcs->unique_list, 0, tcs->unique_list_capacity);
}

void tagcache_search_set_uniqbits(struct tagcache_search *tcs,
                                  void *buffer, long length, int32_t from)
{
    if ((!TAGCACHE_IS_UNIQUE(tcs->type) && !TAGCACHE_IS_NUMERIC(tcs->type))
        || length <= 0)
        return;
    tcs->unique_list = (uint32_t *)buffer;
    tcs->unique_list_capacity = -length;
    tcs->unique_list_count = from;
    memset(buffer, 0, length);
}

int32_t tagcache_search_song(const struct tagcache_search *tcs)
{
    return (tcs->filter_count > 0 || tcs->clause_count > 0
            || TAGCACHE_IS_NUMERIC(tcs->type))
           && tcs->list_position > 0
           ? tcs->seeklist[tcs->list_position - 1].idx_id : -1;
}

void tagcache_search_pass(struct tagcache_search *tcs, void *bits,
                          long length, int32_t from, uint8_t *marks,
                          long marks_length, const char *skip,
                          char *buf, long size, struct tagcache_pass *p)
{
    tagcache_search_set_uniqbits(tcs, bits, length, from);
    const uint32_t span = (uint32_t)length
                          * (TAGCACHE_IS_NUMERIC(tcs->type) ? 8 : 64);
    const int32_t marked = marks_length * 8;
    unsigned int steps = 0;
    p->more = false;
    while (tagcache_get_next(tcs, buf, size))
    {
        /* a whole library's walk in memory takes some tens of ms */
        if ((++steps & 255) == 0)
            yield();
        const int32_t seek = tcs->result_seek;
        if (seek < from)
            continue;
        if ((uint32_t)seek - (uint32_t)from >= span)
        {
            if (!p->more || seek < p->next)
                p->next = seek;
            p->more = true;
            continue;
        }
        if (skip && !strcmp(buf, skip))
            continue;
        const int32_t song = tagcache_search_song(tcs) - p->first;
        if (song < 0)
            p->before++;
        else if (song < marked)
        {
            marks[song >> 3] |= 1u << (song & 7);
            p->marked++;
        }
        else
        {
            p->after++;
            if (song + p->first < p->then)
                p->then = song + p->first;
        }
    }
}

int32_t tagcache_search_span(const struct tagcache_search *tcs)
{
    if (TAGCACHE_IS_NUMERIC(tcs->type))
        return -1;
    if (!TAGCACHE_IS_UNIQUE(tcs->type)
        || (tcs->filter_count == 0 && tcs->clause_count == 0))
        return 0;
#ifdef HAVE_TC_RAMCACHE
    if (tcs->ramsearch)
    {
        const struct tagcache_header *tch =
            (const struct tagcache_header *)tcramcache.hdr->tags[tcs->type];
        return tch && tch->datasize >= 0
               ? (int32_t)sizeof(*tch) + tch->datasize : -1;
    }
#endif
    const int fd = tcs->idxfd[tcs->type];
    const off_t size = fd >= 0 ? ffilesize(fd) : -1;
    return size >= 0 && size <= INT32_MAX ? (int32_t)size : -1;
}

bool tagcache_search_add_filter(struct tagcache_search *tcs,
                                int tag, int seek)
{
    if (tcs->filter_count == TAGCACHE_MAX_FILTERS)
        return false;

    if (TAGCACHE_IS_NUMERIC_OR_NONUNIQUE(tag))
        return false;

    tcs->filter_tag[tcs->filter_count] = tag;
    tcs->filter_seek[tcs->filter_count] = seek;
    tcs->filter_count++;

    return true;
}

bool tagcache_search_add_clause(struct tagcache_search *tcs,
                                struct tagcache_search_clause *clause)
{
    int i;
    int clause_count = tcs->clause_count;

    if (clause_count >= TAGCACHE_MAX_CLAUSES)
    {
        logf("Too many clauses");
        return false;
    }

    if (clause->type != clause_logical_or)
    {
        /* BUGFIX OR'd clauses seem to be mishandled once made into a filter */
        if (clause_count <= 1 || tcs->clause[clause_count - 1]->type != clause_logical_or)
        {
            /* Check if there is already a similar filter in present (filters are
             * much faster than clauses).
             */
            for (i = 0; i < tcs->filter_count; i++)
            {
                if (tcs->filter_tag[i] == clause->tag)
                {
                    return true;
                }
            }
        }

        /* a basename's is the filenames' file, as check_clauses() reads it:
           its own index is past idxfd[] */
        const int tag = clause->tag == tag_virt_basename ? tag_filename
                                                         : clause->tag;
        if (!TAGCACHE_IS_NUMERIC(tag) && tcs->idxfd[tag] < 0)
        {
            char fname[MAX_PATH];
            tcs->idxfd[tag] = open_pathfmt(fname, sizeof(fname), O_RDONLY,
                                           "%s/" TAGCACHE_FILE_INDEX,
                                           tc_stat.db_path, tag);
        }
    }

    tcs->clause[tcs->clause_count] = clause;
    tcs->clause_count++;

    return true;
}

static bool get_next(struct tagcache_search *tcs, bool is_numeric, char *buf, long bufsz)
{
    struct tagfile_entry entry;
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    long flag = 0;
#endif

    if (tcs->idxfd[tcs->type] < 0 && !is_numeric
#ifdef HAVE_TC_RAMCACHE
        && !tcs->ramsearch
#endif
        )
        return false;

    /* Relative fetch. */
    if (tcs->filter_count > 0 || tcs->clause_count > 0 || is_numeric
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
        /* We need to retrieve flag status for dircache. */
        || (tcs->ramsearch && tcs->type == tag_filename)
#endif
        )
    {
        struct tagcache_seeklist_entry *seeklist;

        /* Check for end of list. */
        if (tcs->list_position == tcs->seek_list_count)
        {
            tcs->list_position = 0;

            /* Try to fetch more. */
            if (!build_lookup_list(tcs))
            {
                tcs->valid = false;
                return false;
            }
        }

        seeklist = &tcs->seeklist[tcs->list_position];
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
        flag = seeklist->flag;
#endif
        tcs->position = seeklist->seek;
        tcs->idx_id = seeklist->idx_id;
        tcs->list_position++;
    }
    else
    {
        if (tcs->entry_count == 0)
        {
            tcs->valid = false;
            return false;
        }

        tcs->entry_count--;
    }

    tcs->result_seek = tcs->position;

    if (is_numeric)
    {
        itoa_buf(buf, bufsz, tcs->position);
        tcs->result = buf;
        tcs->result_len = strlen(buf) + 1;
        return true;
    }

    /* Direct fetch. */
#ifdef HAVE_TC_RAMCACHE
    if (tcs->ramsearch)
    {
#ifdef HAVE_DIRCACHE
#ifndef __PCTOOL__
        if (tcs->type == tag_filename && ram_path(tcs->idx_id, buf, bufsz))
        {
            tcs->result_len = strlen(buf) + 1;
            tcs->result     = buf;
            tcs->ramresult  = false;
            return true;
        }
#endif
        if (tcs->type == tag_filename && (flag & FLAG_DIRCACHE))
        {
            ssize_t len = dircache_get_fileref_path(&tcrc_dcfrefs[tcs->idx_id],
                                                    buf, bufsz);
            if (len >= 0)
            {
                tcs->result_len = len + 1;
                tcs->result     = buf;
                tcs->ramresult  = false;
                return true;
            }
            /* else do it the hard way */
        }
#endif /* HAVE_DIRCACHE */

        if (tcs->type != tag_filename)
        {
            struct tagfile_entry *ep;

            ep = (struct tagfile_entry *)&tcramcache.hdr->tags[tcs->type][tcs->position];
            /* don't return ep->tag_data directly as it may move */
            tcs->result_len = strlcpy(buf, ep->tag_data, bufsz) + 1;
            tcs->result = buf;
            tcs->idx_id = ep->idx_id;
            tcs->ramresult = false; /* was true before we copied to buf too */

            /* Increase position for the next run. This may get overwritten. */
            tcs->position += sizeof(struct tagfile_entry) + ep->tag_length;

            return true;
        }
    }
#endif /* HAVE_TC_RAMCACHE */

    if (!open_files(tcs, tcs->type))
    {
        tcs->valid = false;
        return false;
    }

    /* Seek stream to the correct position and continue to direct fetch. */
    lseek(tcs->idxfd[tcs->type], tcs->position, SEEK_SET);

    switch (read_tagfile_entry_and_tag(tcs->idxfd[tcs->type], &entry, buf, bufsz))
    {
        case e_SUCCESS_LEN_ZERO:
        case e_SUCCESS:
             break;
        case e_ENTRY_SIZEMISMATCH:
            logf("read error #5");
            tcs->valid = false;
            return false;
        case e_TAG_TOOLONG:
            tcs->valid = false;
            logf("too long tag #2");
            logf("P:%lX/%" PRIX32, (unsigned long) tcs->position, entry.tag_length);
            return false;
        case e_TAG_SIZEMISMATCH:
            tcs->valid = false;
            logf("read error #4");
            return false;
    }

    /**
     Update the position for the next read (this may be overridden
     if filters or clauses are being used).
     */
    tcs->position += sizeof(struct tagfile_entry) + entry.tag_length;
    str_setlen(buf, entry.tag_length);

    tcs->result = buf;
    tcs->result_len = entry.tag_length + 1;
    tcs->idx_id = entry.idx_id;
    tcs->ramresult = false;

    return true;
}

bool tagcache_get_next(struct tagcache_search *tcs, char *buf, long size)
{
    if (tcs->valid && tagcache_is_usable())
    {
        bool is_numeric = TAGCACHE_IS_NUMERIC(tcs->type);
        while (get_next(tcs, is_numeric, buf, size))
        {
            if (tcs->result_len > 1)
                return true;
        }
    }
#ifdef LOGF_ENABLE
    if (tcs->unique_list_count > 0 && tcs->unique_list_capacity > 0)
        logf(" uniqbuf: %d used / %d avail", tcs->unique_list_count, tcs->unique_list_capacity);
#endif

    return false;
}

bool tagcache_retrieve(struct tagcache_search *tcs, int idxid,
                       int tag, char *buf, long size)
{
    struct index_entry idx;

    *buf = '\0';
    if (!get_index(tcs->masterfd, idxid, &idx, true))
        return false;

    return retrieve(tcs, idxid, &idx, tag, buf, size);
}

void tagcache_search_finish(struct tagcache_search *tcs)
{
    int i;

    if (!tcs->initialized)
        return;

    if (tcs->masterfd >= 0)
    {
        close(tcs->masterfd);
        tcs->masterfd = -1;
    }

    for (i = 0; i < TAG_COUNT; i++)
    {
        if (tcs->idxfd[i] >= 0)
        {
            close(tcs->idxfd[i]);
            tcs->idxfd[i] = -1;
        }
    }

    tcs->ramsearch = false;
    tcs->valid = false;
    tcs->initialized = 0;
    if (write_lock > 0)
        write_lock--;
}

/* Commits held off as an open search holds them, for a thread that yields
   while it goes through the database in memory: commit() waits for the
   holds (write_lock) before it begins, and again before it takes the memory
   (its unload of the RAM cache), so that the entries stay where they are,
   and their names' places in the tags' files. One taken during a commit's
   first reads, before that unload, has the old database meanwhile, the
   new one after it's let go: what's made then is of a commit id that's past
   by its end; one taken after the unload finds no database in memory.
   Deletions and the counts go on meanwhile; a reload of the cache
   (load_ramcache()) waits for the holds too. As tagcache_search() takes it:
   waited for while a commit reads (read_lock), which its steps are all
   within, and false, nothing held, without a database. */
bool tagcache_hold(void)
{
    while (read_lock)
        sleep(1);
    if (tc_stat.commit_step > 0 || !tc_stat.ready)
        return false;
    write_lock++;
    return true;
}

void tagcache_release(void)
{
    if (write_lock > 0)
        write_lock--;
}


#ifndef __PCTOOL__
/* a song's tag_date into the room left of id3v2buf, as Track Info shows a
   file's date */
static void fill_date(struct mp3entry *id3, char *buf, long remaining,
                      long date)
{
    if (date > 0 && remaining > 1)
    {
        tagcache_date_text(buf, remaining, date);
        id3->year_string = buf;
    }
}
#endif

#ifdef HAVE_TC_RAMCACHE
static struct tagfile_entry *get_tag(const struct index_entry *entry, int tag)
{
    return (struct tagfile_entry *)&tcramcache.hdr->tags[tag][entry->tag_seek[tag]];
}

static char* get_tag_string(const struct index_entry *entry, int tag)
{
    char* s = get_tag(entry, tag)->tag_data;
    return strcmp(s, UNTAGGED) ? s : NULL;
}
#endif

#ifdef HAVE_TC_RAMCACHE
/* with the database's memory held still */
static bool entry_album_key(const struct index_entry *idx, uint32_t *album,
                            unsigned int *order)
{
    const char *name = get_tag_string(idx, tag_album);
    if (!name)
        return false;
    /* FNV-1a over the name, its end, and the album artist's */
    uint32_t hash = 2166136261u;
    do
        hash = (hash ^ (unsigned char)*name) * 16777619u;
    while (*name++);
    for (name = get_tag(idx, tag_albumartist)->tag_data; *name; name++)
        hash = (hash ^ (unsigned char)*name) * 16777619u;
    *album = hash;
    *order = ((MAX(idx->tag_seek[tag_discnumber], 0) & 63) << 10)
             | (MAX(idx->tag_seek[tag_tracknumber], 0) & 1023);
    return true;
}
#endif

bool tagcache_album_key(const char *path, uint32_t *album, unsigned int *order)
{
#ifdef HAVE_TC_RAMCACHE
    const long idx_id = tagcache_find_entry(path);
    if (idx_id < 0)
        return false;
    tcrc_buffer_lock();
    const bool known = entry_album_key(&tcramcache.hdr->indices[idx_id], album,
                                       order);
    tcrc_buffer_unlock();
    return known;
#else
    (void)path; (void)album; (void)order;
    return false;
#endif
}

bool tagcache_artist_key(const char *path, long idx_id, uint32_t *key)
{
#ifdef HAVE_TC_RAMCACHE
    if (path)
        idx_id = tagcache_find_entry(path);
    else if (!tagcache_finds_entries() || idx_id >= current_tcmh.tch.entry_count)
        return false;
    if (idx_id < 0)
        return false;
    tcrc_buffer_lock();
    const struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    const char *name = (idx->flag & FLAG_DELETED) ? NULL
                                                  : get_tag_string(idx, tag_artist);
    const bool known = name && *name;
    if (known)
    {
        /* FNV-1a over the name, as the albums' */
        uint32_t hash = 2166136261u;
        for (; *name; name++)
            hash = (hash ^ (unsigned char)*name) * 16777619u;
        *key = hash;
    }
    tcrc_buffer_unlock();
    return known;
#else
    (void)path; (void)idx_id; (void)key;
    return false;
#endif
}

int tagcache_album_keys(int first, struct album_key *keys, int n)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tagcache_finds_entries() || first < 0)
        return -1;
    n = MIN(n, current_tcmh.tch.entry_count - first);
    tcrc_buffer_lock();
    for (int i = 0; i < n; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[first + i];
        uint32_t album = 0;
        unsigned int order = 0;
        const bool known = !(idx->flag & FLAG_DELETED)
                           && entry_album_key(idx, &album, &order);
        keys[i] = (struct album_key){ album, order, known };
    }
    tcrc_buffer_unlock();
    return MAX(n, 0);
#else
    (void)first; (void)keys; (void)n;
    return -1;
#endif
}

bool tagcache_album_keys_inputs(uint32_t *inputs)
{
#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__)
    /* as of the entries' generation they were worked out at */
    static struct {
        unsigned long generation;
        bool known;
        uint32_t inputs;
    } kept;
    if (!tagcache_finds_entries())
        return false;
    const unsigned int loaded = ramcache_generation;
    const unsigned long generation = tagcache_entries_generation();
    if (generation && kept.generation == generation)
    {
        if (kept.known)
            *inputs = kept.inputs;
        return kept.known;
    }
    /* a path of two entries is found as either */
    const struct path_name *names = core_get_data_pinned(ram_names_handle);
    bool distinct = true;
    for (long i = 1; i < ram_names_count && distinct; i++)
        distinct = names[i].hash != names[i - 1].hash;
    core_put_data_pinned((void *)names);
    if (!distinct)
    {
        kept.generation = generation;
        kept.known = false;
        return false;
    }
    /* the pass in pieces, the other threads let run between them, with
       commits held off: it goes over every entry, as long as the passes of
       tagcache_for_each_track_yielding() */
    const bool held = tagcache_hold();
    uint32_t hash = 2166136261u;
    tcrc_buffer_lock();
    for (int i = 0; i < current_tcmh.tch.entry_count; i++)
    {
        if (held && (i & 4095) == 0)
        {
            yield();
            /* let go meanwhile by a reload or a rebuild: none to hash */
            if (!tc_stat.ramcache || ramcache_generation != loaded)
                break;
        }
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        /* nor a podcast's episode, which a Delete on the iPod removes
           without a commit (tagcache_delete_track()): the file of the keys
           stays the library's, its music's keys as they were */
        if ((idx->flag & FLAG_DELETED) || ram_kind(i) == 1)
            continue;
        const int32_t of[] = {
            i, idx->tag_seek[tag_album], idx->tag_seek[tag_albumartist],
            idx->tag_seek[tag_discnumber], idx->tag_seek[tag_tracknumber]
        };
        for (size_t k = 0; k < ARRAYLEN(of); k++)
            hash = (hash ^ (uint32_t)of[k]) * 16777619u;
    }
    tcrc_buffer_unlock();
    if (held)
        tagcache_release();
    if (!tc_stat.ramcache || ramcache_generation != loaded)
        return false;
    *inputs = hash;
    /* not kept if anything changed as the pass let the others run */
    if (generation && generation == tagcache_entries_generation())
    {
        kept.generation = generation;
        kept.known = true;
        kept.inputs = hash;
    }
    return true;
#else
    (void)inputs;
    return false;
#endif
}

#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
static long get_tag_numeric(const struct index_entry *entry, int tag, int idx_id)
{
    return check_virtual_tags(tag, idx_id, entry);
}

/* The rating of a file, from the database in RAM, or 0: it's not in the file */
int tagcache_get_rating(const char *filename)
{
    if (!tc_stat.ready || !tc_stat.ramcache)
        return 0;

    int idx_id = find_entry_ram(filename);
    if (idx_id < 0)
        return 0;

    return get_tag_numeric(&tcramcache.hdr->indices[idx_id], tag_rating, idx_id);
}

bool tagcache_fill_tags(struct mp3entry *id3, const char *filename)
{
    struct index_entry *entry;
    int idx_id;

    if (!tc_stat.ready || !tc_stat.ramcache)
        return false;

    /* Find the corresponding entry in tagcache. */

    if (filename != NULL)
        memset(id3, 0, sizeof(struct mp3entry));
    else /* Note: caller clears id3 prior to call */
        filename = id3->path;

    idx_id = find_entry_ram(filename);
    if (idx_id < 0)
        return false;

    /* Not in id3->path, which being set says all of this is what the file said */
    id3->path_codectype = probe_file_format(filename);

    entry = &tcramcache.hdr->indices[idx_id];

    char* buf = id3->id3v2buf;
    ssize_t remaining = sizeof(id3->id3v2buf);

    /* this macro sets id3 strings by copying to the id3v2buf */
#define SET(x, y) do                                                           \
    {                                                                          \
        if (remaining > 0)                                                     \
        {                                                                      \
            x          = NULL; /* initialize with null if tag doesn't exist */ \
            char* src = get_tag_string(entry, y);                              \
            if (src)                                                           \
            {                                                                  \
                x = buf;                                                       \
                size_t len = strlcpy(buf, src, remaining) +1;                  \
                buf += len; remaining -= len;                                  \
            }                                                                  \
        }                                                                      \
    } while(0)


    SET(id3->title,         tag_title);
    SET(id3->artist,        tag_artist);
    SET(id3->album,         tag_album);
    SET(id3->genre_string,  tag_genre);
    SET(id3->composer,      tag_composer);
    SET(id3->comment,       tag_comment);
    SET(id3->albumartist,   tag_albumartist);
    SET(id3->grouping,      tag_grouping);

    id3->length     = get_tag_numeric(entry, tag_length, idx_id);
    id3->playcount  = get_tag_numeric(entry, tag_playcount, idx_id);
    id3->rating     = get_tag_numeric(entry, tag_rating, idx_id);
    id3->lastplayed = get_tag_numeric(entry, tag_lastplayed, idx_id);
    id3->score      = get_tag_numeric(entry, tag_virt_autoscore, idx_id) / 10;
    id3->year       = get_tag_numeric(entry, tag_year, idx_id);
    fill_date(id3, buf, remaining, get_tag_numeric(entry, tag_date, idx_id));

    id3->discnum = get_tag_numeric(entry, tag_discnumber, idx_id);
    id3->tracknum = get_tag_numeric(entry, tag_tracknumber, idx_id);
    id3->bitrate = get_tag_numeric(entry, tag_bitrate, idx_id);
    if (id3->bitrate == 0)
        id3->bitrate = 1;

    if (itunesdb_resumes(filename))
    {
        id3->elapsed = get_tag_numeric(entry, tag_lastelapsed, idx_id);
        logf("tagcache_fill_tags: Set elapsed for %s to %lX\n",
             id3->title, id3->elapsed);

        id3->offset = get_tag_numeric(entry, tag_lastoffset, idx_id);
        logf("tagcache_fill_tags: Set offset for %s to %lX\n",
             id3->title, id3->offset);
    }

    return true;
}
#endif /* defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE) */

#ifndef __PCTOOL__
/* The words of a file the file itself has none of, from the database: for
   one iTunesDB lists, what it says, as the stock firmware shows it. iOpenPod
   leaves the files it converts without tags. The rest of id3 stays the file's.
   The buffering thread calls it, which must never wait for a commit: one
   taking the audio buffer waits for that thread, through the audio thread */
bool tagcache_fill_text(struct mp3entry *id3, const char *filename)
{
    static const int tags[] = {
        tag_title, tag_artist, tag_album, tag_genre,
        tag_composer, tag_comment, tag_albumartist, tag_grouping
    };
    char **fields[] = {
        &id3->title, &id3->artist, &id3->album, &id3->genre_string,
        &id3->composer, &id3->comment, &id3->albumartist, &id3->grouping
    };
    long year, date, disc, track;
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    /* from memory alone, which a commit unloads before it starts */
    if (!tc_stat.ready || !tc_stat.ramcache)
        return false;
    int idx_id = find_entry_ram(filename);
    if (idx_id < 0)
        return false;
    const struct index_entry *entry = &tcramcache.hdr->indices[idx_id];
#else
    /* the simulator's, without the database in memory: from the disk,
       unless a commit has it */
    struct tagcache_search tcs;
    if (read_lock || !tagcache_find_index(&tcs, filename))
        return false;
#endif

    /* what else of the file's could be in id3v2buf, written over */
    id3->disc_string = id3->track_string = id3->year_string = NULL;
    id3->mb_track_id = NULL;
    char *buf = id3->id3v2buf;
    long remaining = sizeof(id3->id3v2buf);
    for (unsigned i = 0; i < ARRAYLEN(tags); i++)
    {
        *fields[i] = NULL;
        if (remaining <= 1)
            continue;
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
        const char *src = get_tag_string(entry, tags[i]);
        if (!src)
            continue;
        strlcpy(buf, src, remaining);
#else
        if (!tagcache_retrieve(&tcs, tcs.idx_id, tags[i], buf, remaining)
            || !strcmp(buf, UNTAGGED))
            continue;
#endif
        if (!*buf)
            continue;
        *fields[i] = buf;
        long len = strlen(buf) + 1;
        buf += len;
        remaining -= len;
    }
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    year = get_tag_numeric(entry, tag_year, idx_id);
    date = get_tag_numeric(entry, tag_date, idx_id);
    disc = get_tag_numeric(entry, tag_discnumber, idx_id);
    track = get_tag_numeric(entry, tag_tracknumber, idx_id);
#else
    year = tagcache_get_numeric(&tcs, tag_year);
    date = tagcache_get_numeric(&tcs, tag_date);
    disc = tagcache_get_numeric(&tcs, tag_discnumber);
    track = tagcache_get_numeric(&tcs, tag_tracknumber);
    tagcache_search_finish(&tcs);
#endif
    if (!id3->year && year > 0)
    {
        id3->year = year;
        fill_date(id3, buf, remaining, date);
    }
    if (!id3->discnum && disc > 0)
        id3->discnum = disc;
    if (id3->tracknum <= 0 && track > 0)
        id3->tracknum = track;
    return true;
}
#endif

#ifndef __PCTOOL__
/* The cover of the album of a file outside Finder's folder, by its tags in
   the database as itunesdb_find_track_art() takes a playing song's: none
   for a song without an album. From memory alone on the iPod, nothing
   copied; the simulator's from the disk. */
bool tagcache_find_album_art(const char *filename, struct itunesdb_art *art)
{
#ifdef ITUNESDB_HAVE_ART
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    if (!tc_stat.ready || !tc_stat.ramcache)
        return false;
    const int idx_id = find_entry_ram(filename);
    /* its search may have yielded, and the database gone from memory */
    if (idx_id < 0 || !tc_stat.ready || !tc_stat.ramcache)
        return false;
    /* the names where they are, held still while they're read */
    tcrc_buffer_lock();
    const struct index_entry *entry = &tcramcache.hdr->indices[idx_id];
    const char *album = get_tag_string(entry, tag_album);
    const char *artist = get_tag_string(entry, tag_albumartist);
    if (!artist || !*artist)
        artist = get_tag_string(entry, tag_artist);
    const bool found = album && *album
        && itunesdb_find_album_art(album, artist, filename, art);
    tcrc_buffer_unlock();
    return found;
#else
    struct tagcache_search tcs;
    char album[MAX_PATH], artist[MAX_PATH];
    if (read_lock || !tagcache_find_index(&tcs, filename))
        return false;
    bool found = tagcache_retrieve(&tcs, tcs.idx_id, tag_album, album,
                                   sizeof(album))
                 && *album && strcmp(album, UNTAGGED);
    if (found
        && (!tagcache_retrieve(&tcs, tcs.idx_id, tag_albumartist, artist,
                               sizeof(artist))
            || !*artist || !strcmp(artist, UNTAGGED))
        && !tagcache_retrieve(&tcs, tcs.idx_id, tag_artist, artist,
                              sizeof(artist)))
        artist[0] = '\0';
    tagcache_search_finish(&tcs);
    return found && itunesdb_find_album_art(album, artist, filename, art);
#endif
#else
    (void)filename; (void)art;
    return false;
#endif
}
#endif /* !__PCTOOL__ */

#ifdef TAGCACHE_SORT_FIELDS
/* The Sort fields the scan finds in the tags of songs outside Finder's
   folder, for the commit (load_sort_pairs()): in a file of their own made
   with the first, through a buffer, its header written as the scan's is */
static int sort_scan_fd = -1;
static struct tagcache_sort_header sort_scan_header;
static unsigned char sort_scan_buf[1024];
static size_t sort_scan_used;

static bool sort_scan_flush(void)
{
    bool ok = !sort_scan_used
        || write(sort_scan_fd, sort_scan_buf, sort_scan_used)
           == (ssize_t)sort_scan_used;
    sort_scan_used = 0;
    return ok;
}

static void sort_scan_put(const void *data, size_t len)
{
    if (sort_scan_used + len > sizeof(sort_scan_buf) && !sort_scan_flush())
    {
        scan_write_failed();
        return;
    }
    memcpy(sort_scan_buf + sort_scan_used, data, len);
    sort_scan_used += len;
    sort_scan_header.crc = crc_32(data, len, sort_scan_header.crc);
}

/* the Sort field of a song's name for a tag, kept if it sorts otherwise */
static void sort_scan_add(int tag, const char *name, const char *value)
{
    if (!name || !value || !*name || !*value)
        return;
    const char *a = sortkey_start(name, true), *b = sortkey_start(value, false);
    if (sortkey_group(a) == sortkey_group(b) && !sortkey_compare_from(a, b))
        return;
    unsigned char head[TAGCACHE_SORT_PAIR_HEAD];
    const size_t name_size = strlen(name) + 1, value_size = strlen(value) + 1;
    if (!tagcache_sort_pair_head(head, tag, name_size, value_size))
        return;
    if (sort_scan_fd < 0)
    {
        sort_scan_fd = open_db_fd(TAGCACHE_FILE_SORT_SCAN,
                                  O_WRONLY | O_CREAT | O_TRUNC);
        if (sort_scan_fd < 0)
            return;
        sort_scan_header = (struct tagcache_sort_header){
            TAGCACHE_SORT_MAGIC, TAGCACHE_SORT_VERSION, 0, 0xffffffff, 0, 0
        };
        /* counted at a sync's checkpoints (scan_checkpoint()) and at the
           end: none before, if cut short */
        struct tagcache_sort_header none = sort_scan_header;
        none.magic = 0;
        write(sort_scan_fd, &none, sizeof(none));
        sort_scan_used = 0;
    }
    sort_scan_put(head, sizeof(head));
    sort_scan_put(name, name_size);
    sort_scan_put(value, value_size);
    sort_scan_header.count++;
}

/* at the end of the scan, with its file of new entries */
static void sort_scan_close(void)
{
    if (sort_scan_fd < 0)
        return;
    /* not after a failed write: the last checkpoint's header stays, and
       the files go (do_tagcache_build()) */
    if (!scan_failed
        && (!sort_scan_flush() || !scan_sync(sort_scan_fd)
            || lseek(sort_scan_fd, 0, SEEK_SET) != 0
            || write(sort_scan_fd, &sort_scan_header,
                     sizeof(sort_scan_header)) != sizeof(sort_scan_header)))
        scan_write_failed();
    close(sort_scan_fd);
    sort_scan_fd = -1;
}

/* A song's Sort fields for each tag the database has its names in, as
   add_tagcache() takes them: the album artist is the artist's where there's
   none, and so the canonical artist the album artist's */
static void sort_scan_song(const struct mp3entry *id3, bool has_artist,
                           bool albumartist_is_artist)
{
    sort_scan_add(tag_artist, id3->artist, id3->artist_sort);
    sort_scan_add(tag_albumartist, id3->albumartist, albumartist_is_artist
                  ? id3->artist_sort : id3->albumartist_sort);
    if (has_artist)
        sort_scan_add(tag_virt_canonicalartist, id3->artist, id3->artist_sort);
    else
        sort_scan_add(tag_virt_canonicalartist, id3->albumartist,
                      id3->albumartist_sort);
    sort_scan_add(tag_album, id3->album, id3->album_sort);
    sort_scan_add(tag_title, id3->title, id3->title_sort);
    sort_scan_add(tag_composer, id3->composer, id3->composer_sort);
}
#endif /* TAGCACHE_SORT_FIELDS */

#ifndef __PCTOOL__
/* The entries the scan adds again, for the commit to delete
   (TAGCACHE_FILE_REPLACED): noted a few at a time, all on the disk before
   the scan's file has its header, which makes it one to commit */
static struct replaced_entry replaced[32];
static int replaced_used;
static int replaced_made; /* 1 the file made, 0 not yet, -1 a write failed */

/* with the scan's file made anew: one of a scan before goes with its own */
static void replaced_start(void)
{
    replaced_used = 0;
    replaced_made = 0;
    remove_db_file(TAGCACHE_FILE_REPLACED);
}

/* those noted to the file, made with the first: false once a write failed */
static bool replaced_flush(void)
{
    if (replaced_used > 0 && replaced_made >= 0)
    {
        const int fd = open_db_fd(TAGCACHE_FILE_REPLACED, replaced_made ?
                                  O_WRONLY | O_APPEND :
                                  O_WRONLY | O_CREAT | O_TRUNC);
        const int32_t magic = TAGCACHE_MAGIC;
        const ssize_t size = replaced_used * sizeof(replaced[0]);
        bool ok = fd >= 0
            && (replaced_made
                || write(fd, &magic, sizeof(magic)) == sizeof(magic))
            && write(fd, replaced, size) == size;
        if (fd >= 0)
            ok = close(fd) == 0 && ok;
        replaced_made = ok ? 1 : -1;
        replaced_used = 0;
    }
    return replaced_made >= 0;
}

#if !defined(PLUGIN)
static bool scan_checkpoints_end(void);
#endif

/* the entry idx_id, as idx on the disk has it, to go when the commit takes
   the one the scan adds for its file now: false if it can't be noted, and
   the scan then fails, its file left uncommitted, rather than leave two
   entries for one file */
static bool replaced_note(int idx_id, const struct index_entry *idx)
{
    if ((replaced_used == ARRAYLEN(replaced) && !replaced_flush())
        || replaced_made < 0
#if !defined(PLUGIN)
        || (replaced_used == 0 && replaced_made == 0
            && !scan_checkpoints_end())
#endif
        )
    {
        scan_write_failed();
        return false;
    }
    replaced[replaced_used++] = (struct replaced_entry){
        idx_id, idx->tag_seek[tag_filename], idx->tag_seek[tag_mtime], 0
    };
    return true;
}
#endif /* !__PCTOOL__ */

/* The scan's file of new entries, its header counting them at a sync's
   checkpoints (scan_checkpoint()) and at the end, none before. The check
   outside Finder's folder makes it only for one it finds: made and
   removed again at every USB connection, it wrote to the disk for nothing. */
static bool open_scan_temp(void)
{
#ifdef TAGCACHE_SORT_FIELDS
    remove_db_file(TAGCACHE_FILE_SORT_SCAN); /* of another scan's, cut short */
#endif
    cachefd = open_db_fd(TAGCACHE_FILE_TEMP, O_RDWR | O_CREAT | O_TRUNC);
    if (cachefd < 0)
    {
        logf("master file open failed: %s", TAGCACHE_FILE_TEMP);
        scan_write_failed();
        return false;
    }
    struct tagcache_header header;
    memset(&header, 0, sizeof(struct tagcache_header));
    if (write(cachefd, &header, sizeof(struct tagcache_header))
        != sizeof(struct tagcache_header))
    {
        scan_write_failed();
        close(cachefd);
        cachefd = -1;
        remove_scan_files();
        return false;
    }
    tagfile_wbuf_used = 0;
#ifndef __PCTOOL__
    replaced_start();
#endif
    return true;
}

static inline void write_item(const char *item)
{
    int len = strlen(item) + 1;

    data_size += len;
    scan_put(item, len);
}

static int check_if_empty(char **tag)
{
    int length;

    if (*tag == NULL || **tag == '\0')
    {
        *tag = UNTAGGED;
        return sizeof(UNTAGGED); /* Tag length */
    }

    length = strlen(*tag);
    if (length > TAG_MAXLEN)
    {
        logf("over length tag: %s", *tag);
        length = TAG_MAXLEN;
        str_setlen((*tag), length);
    }

    return length + 1;
}

#ifdef __PCTOOL__
static void db_log(const char *prefix, const char *msg)
{
    /* Crude logging for the sim - to aid in debugging */
    int logfd = open(ROCKBOX_DIR "/database.log",
                     O_WRONLY | O_APPEND | O_CREAT, 0666);
    if (logfd >= 0)
    {
        write(logfd, prefix, strlen(prefix));
        write(logfd, ": ", 2);
        write(logfd, msg, strlen(msg));
        write(logfd, "\n", 1);
        close(logfd);
    }
}
#endif

#ifndef __PCTOOL__
/* While the database is built, the files it already has, by a hash of their
 * path, and its index open. Without them every file is looked up by reading
 * the filename file through, which takes about a second for a library of
 * 13k files on the iPod, and the index is opened for each of them. */
static int build_names_handle;
static long build_names_count;
static bool build_names_timed; /* the names have the times of their entries */
/* the database in memory has every name, which the scan looks up first */
static bool build_names_in_ram;
/* the filename file, read whole, has no name left */
static bool build_names_none;
static int build_masterfd = -1;
#endif /* !__PCTOOL__ */

/* the import after a sync, for tagcache_get_import() */
static bool sync_found;
static volatile int import_phase;
/* what the import under way began as (tagcache_import_kind()) */
static volatile int import_kind;
static volatile int import_done, import_total;
/* the tracks the sync's reading read, for its scan's bar */
static int import_tracks;
/* What of a phase is under way, for Updating Library's step of it
   (tagcache_get_step()): Finder's walk and pass (check_synced_files()),
   under the counts' phase or the check's; and the history's snapshot after
   the counts (history_sync_phase()) */
enum { IMPORT_PART_OWN, IMPORT_PART_SYNCED, IMPORT_PART_HISTORY };
static volatile int import_part;
/* check_outside() under way: its commit and load, and its look at Finder's
   songs, are steps of their own, or, after an import or after the boot's
   own work, the check's one bar */
static volatile bool check_running;
/* import_unchanged()'s look at the files, under the load's phase, which the
   scan follows if a song changed: set before that phase, so that a poll
   never sees the phase alone, and kept until the scan's (set_import_phase()) */
static volatile bool unchanged_walk;
/* a sync's import set to begin with Listening History's plays
   (history_sync_phase()), under the reading's phase set before them: shown
   as the plays' step until their own phase comes */
static volatile bool plays_due;

/* Updating Library's phases for health.log: the time in each, and its done
   and total as it ended, the largest; noted on one line as it goes back to
   none, if it took a second or more, and set to begin again */
#define IMPORT_PHASES (TAGCACHE_IMPORT_HISTORY + 1)
static struct
{
    long start; /* of the phase going on */
    long ticks[IMPORT_PHASES];
    int done[IMPORT_PHASES], total[IMPORT_PHASES];
    /* the FAT's sectors read one at a time, and their time: as of the
       phase's start, then each phase's */
    unsigned long fat_at, fat_us_at;
    unsigned long fat[IMPORT_PHASES], fat_us[IMPORT_PHASES];
    bool any;
} phase_times;

/* Updating Library's bars of the commit (Saving Library) and of the load
   (Loading Library), each its own step's from none (tagcache_get_step()).
   The commit's by its steps, its tag files built and then its end. The
   load's in per mille: its tag files read to LOAD_READ, the names' sort
   after them, which has no count, short of its end; or, when the pass over
   the sideloaded files gone after a sync's import follows it under its
   phase (load_pass_due), to LOAD_PASS_READ, the pass then to the end. The
   shares are estimates, not measures of each library: health.log's
   "library load:" line gives the parts' times. */
#define BAR_WHOLE 1000
#define LOAD_READ 900
#define LOAD_PASS_READ 800
static volatile int commit_built;  /* the commit's steps over, its end one */
static volatile int load_done;     /* of BAR_WHOLE, the load's and its pass's */
static bool load_pass_due;         /* that pass follows the load */

/* the tag files the commit builds and the load reads, of the tags before
   the given one: each tag's that isn't numeric */
static int tag_files(int before)
{
    int files = 0;
    for (int tag = 0; tag < MIN(before, TAG_COUNT); tag++)
        files += !TAGCACHE_IS_NUMERIC(tag);
    return files;
}

/* the steps of commit(): a tag file each, then its end */
static int commit_steps(void)
{
    return tag_files(TAG_COUNT) + 1;
}

/* the share of the load's bar its tag files fill */
static int load_read_share(void)
{
    return load_pass_due ? LOAD_PASS_READ : LOAD_READ;
}

/* The load's parts timed for health.log, in ticks, as Updating Library
   shows them (under LOADING or Finder's playlists' step): its tag files, the
   names' sort and the rest of load_ramcache() after them, and a sync's pass
   after it; noted with the phases' line */
static struct { long tags, sort, pass; int loads; } load_times;

#ifndef __PCTOOL__
#ifdef HAVE_TC_RAMCACHE
/* Finder's playlists made again at a boot, then the database loaded into
   memory under their phase (the tagcache thread's playlists_made): the
   playlists' count, then the load's bar as Loading Library's
   (tagcache_get_step()). Kept for a load only as the phase begins with Load
   to RAM on and the database not yet in memory */
static bool playlists_load;    /* a load is to follow, as the phase began */
static bool playlists_loading; /* and has begun */

/* the load's bar by its tag files read of those there are, the tags before
   read, to its share; under the playlists' phase too */
static void load_bar_tag(int read)
{
    if (import_phase == TAGCACHE_IMPORT_PLAYLISTS && playlists_load)
        playlists_loading = true;
    else if (import_phase != TAGCACHE_IMPORT_LOADING)
        return;
    load_done = MAX(load_done, load_read_share() * tag_files(read)
                               / MAX(tag_files(TAG_COUNT), 1));
}
#endif

/* The files the walk of Finder's folder in the dircache before Finder's
   pass meets (synced_walk()), by the songs the database in memory has there:
   none without that walk */
static long finder_files(void)
{
    long files = 0;
#if defined(HAVE_DIRCACHE) && defined(HAVE_TC_RAMCACHE)
    if (!tc_stat.ramcache || !tcramcache.hdr)
        return 0;
    const uint8_t *kinds = ram_kinds();
    const long n = MIN(current_tcmh.tch.entry_count, ram_kinds_count);
    for (long i = 0; i < n; i++)
        files += !(kinds[i] & RAM_KIND_OUTSIDE)
                 && !(tcramcache.hdr->indices[i].flag & FLAG_DELETED);
#endif
    return files;
}

/* and the pass's part after LOAD_PASS_READ, at its nth entry: a unit short
   of the end, which the pass's own end has to come; on the disk's path its
   count reaches the entries at the last */
static void load_bar_pass(long n)
{
    const long entries = MAX(current_tcmh.tch.entry_count, 1);
    load_done = MAX(load_done, LOAD_PASS_READ
                    + (int)((BAR_WHOLE - LOAD_PASS_READ) * MIN(n, entries - 1)
                            / entries));
}

/* The counts' phase's bars, in entries, by its passes in turn, as planned
   at the first one's first entry. Updating Play Counts': first, if the
   import makes them, the pass for the plays and ratings offered to Finder
   and not yet taken (itunesdb.c's unsent_make(), tagcache_counts_unsent()):
   from memory by the paths' hashes (tagcache_runtime_by_hash()), or over
   every entry; then the counts' pass (tagcache_update_runtime()), each a
   pass's part. Then Scanning Synced Songs', its own step
   (tagcache_get_step()): the walk of Finder's folder, by its files
   (finder_files()), and the pass over Finder's songs (check_synced_files()),
   only after an import that scanned: a sync that changed no song, as one of
   plays alone, has none (the tagcache thread's Q_IMPORT_ITUNES). The
   history's snapshot after them is a step of its own, Scanning External
   Plays, with no count. */
/* Updating Play Counts' passes fill this much of its bar, in per mille, the
   import's writes after them (the state, the tags promoted) the rest: an
   estimate by an iPod Video's health.log (J71, 2026-12-08: the import
   3140 ms, its pass 1770 ms, the state 250 ms, the rest not split) */
#define COUNTS_PASSES 900
static long counts_entries; /* a pass's part, as planned: none until then */
static long counts_walk;    /* the walk's files */
static bool counts_finder;  /* this import scanned (phase_bar_enter()) */
static bool counts_unsent;  /* the offers' pass has the first part */
static bool counts_offers;  /* and is under way */

/* the bar's parts, as its first pass begins: a pass's part is the
   database's entries, whichever pass that is, each scaling its own count to
   it (counts_bar()). The pass by the hashes counts fewer, the names in
   memory, without the entries deleted or with none (ram_names_count);
   Finder's pass goes up to the entries. */
static void counts_plan(void)
{
    counts_entries = MAX(current_tcmh.tch.entry_count, 1);
    counts_walk = counts_finder ? finder_files() : 0;
    import_total = (counts_unsent ? counts_entries : 0) + counts_entries
                   + (counts_finder ? counts_walk + counts_entries : 0);
}

/* where the counts' own pass ends */
static long counts_passed(void)
{
    return (counts_unsent ? 2 : 1) * counts_entries;
}

/* the offers' pass or the counts' at its ith entry of n */
static void counts_bar(long i, long n)
{
    if (counts_entries <= 0)
        counts_plan();
    const long from = counts_offers ? 0 : counts_passed() - counts_entries;
    const long at = n > 0 ? (long)((int64_t)MIN(MAX(i, 0), n)
                                   * counts_entries / n) : 0;
    import_done = MAX(import_done, from + at);
}

void tagcache_counts_unsent(bool going)
{
    if (import_phase != TAGCACHE_IMPORT_COUNTS)
        return;
    /* its part only if the bar isn't planned yet: else it waits there */
    if (going && counts_entries <= 0)
        counts_unsent = true;
    counts_offers = going;
}

/* Finder's pass after it, at its nth entry */
static void counts_bar_pass(long n)
{
    if (counts_entries <= 0)
        counts_plan();
    import_done = MAX(import_done, counts_passed() + counts_walk
                                   + MIN(n, counts_entries));
}

#if !defined(PLUGIN) && defined(HAVE_DIRCACHE) && defined(HAVE_TC_RAMCACHE)
/* A bar at the nth file of the walk of Finder's folder, under the phase it
   comes in: the check's (check_bar_plan()), also after its commit
   (check_outside()), or the counts', after their pass */
static void walk_bar(long n)
{
    if (import_phase == TAGCACHE_IMPORT_CHECKING)
        import_done = MAX(import_done, MIN(check_synced_at + n, check_pass_at));
    else if (import_phase == TAGCACHE_IMPORT_COUNTS)
    {
        if (counts_entries <= 0)
            counts_plan();
        import_done = MAX(import_done, counts_passed() + MIN(n, counts_walk));
    }
}
#endif
#endif /* !__PCTOOL__ */

/* The bar of a sync's scan (Looking for New Songs), by the songs its walk
   meets:
   each counted as the walk goes on past it, its read then over, as the
   check's are (check_bar_read()). A long parse waits at its song's place in
   the walk, the last one's short of the end. */
static int scan_owed; /* the song whose tags the scan reads */

static void scan_bar_step(void)
{
    if (import_phase != TAGCACHE_IMPORT_SCANNING)
        return;
    import_done += scan_owed;
    scan_owed = 1;
}

/* the bars above, as a phase begins */
static void phase_bar_enter(int was, int phase)
{
    /* An import's bar from none, not from where the last one ended: a sync's
       reading and Rebuild Synced Covers set their phase before their first
       count, and a second sync in a boot opened on the first one's full
       bar. Each step entered from none sets its own count, or none, after
       this; the load under Finder's playlists' phase has a bar of its own
       (load_done) */
    if (was == TAGCACHE_IMPORT_NONE)
        import_done = import_total = 0;
#ifndef __PCTOOL__
    /* an import begins from none; Finder's pass follows its counts only if
       it scans */
    if (was == TAGCACHE_IMPORT_NONE)
        counts_finder = false;
    if (phase == TAGCACHE_IMPORT_SCANNING)
        counts_finder = true;
    if (phase == TAGCACHE_IMPORT_COUNTS && was != phase)
    {
        counts_entries = 0;
        counts_unsent = counts_offers = false;
    }
#ifdef HAVE_TC_RAMCACHE
    if (phase == TAGCACHE_IMPORT_PLAYLISTS && was != phase)
    {
        playlists_load = global_settings.tagcache_ram && !tc_stat.ramcache;
        playlists_loading = false;
        load_done = 0;
    }
#endif
#endif
    if (phase == TAGCACHE_IMPORT_SCANNING && was != phase)
        scan_owed = 0;
    /* each from none, also entered again, as the load after a sort inside
       it (update_and_reload()): Updating Library holds a step's bar where
       it was meanwhile */
    if (phase == TAGCACHE_IMPORT_SAVING && was != phase)
        commit_built = 0;
    if (phase == TAGCACHE_IMPORT_LOADING && was != phase)
        load_done = 0;
}

static void set_import_phase(int phase)
{
    static const char * const names[IMPORT_PHASES] = {
        [TAGCACHE_IMPORT_READING] = "reading",
        [TAGCACHE_IMPORT_SCANNING] = "scanning",
        [TAGCACHE_IMPORT_SAVING] = "saving",
        [TAGCACHE_IMPORT_LOADING] = "loading",
        [TAGCACHE_IMPORT_COUNTS] = "counts",
        [TAGCACHE_IMPORT_COVERS] = "covers",
        [TAGCACHE_IMPORT_SLIDES] = "slides",
        [TAGCACHE_IMPORT_CHECKING] = "checking",
        [TAGCACHE_IMPORT_PLAYLISTS] = "playlists",
        [TAGCACHE_IMPORT_PLAYS] = "plays",
        [TAGCACHE_IMPORT_HISTORY] = "history",
    };
    const long now = current_tick;
    unsigned long fat, fat_us;
    health_fat_reads(&fat, &fat_us);
    const int was = import_phase;
    if (was > TAGCACHE_IMPORT_NONE && was < IMPORT_PHASES)
    {
        phase_times.ticks[was] += now - phase_times.start;
        /* the commit's and the load's, by their own bars: they leave the
           counts as the step before had them, as a check's */
        int done = import_done, total = import_total;
        if (was == TAGCACHE_IMPORT_SAVING)
        {
            done = MIN(commit_built, commit_steps());
            total = commit_steps();
        }
        else if (was == TAGCACHE_IMPORT_LOADING)
        {
            done = load_done;
            total = BAR_WHOLE;
        }
        phase_times.done[was] = MAX(phase_times.done[was], done);
        phase_times.total[was] = MAX(phase_times.total[was], total);
        phase_times.fat[was] += fat - phase_times.fat_at;
        phase_times.fat_us[was] += fat_us - phase_times.fat_us_at;
        phase_times.any = true;
    }
    phase_bar_enter(was, phase);
    import_phase = phase;
    if (phase == TAGCACHE_IMPORT_NONE)
        import_kind = TAGCACHE_IMPORT_OTHER;
    if (phase == TAGCACHE_IMPORT_PLAYS || phase == TAGCACHE_IMPORT_NONE)
        plays_due = false;
    if (phase != TAGCACHE_IMPORT_LOADING)
        unchanged_walk = false;
    phase_times.start = now;
    phase_times.fat_at = fat;
    phase_times.fat_us_at = fat_us;
    if (phase != TAGCACHE_IMPORT_NONE || !phase_times.any)
        return;
    long all = 0;
    for (int i = 0; i < IMPORT_PHASES; i++)
        all += phase_times.ticks[i];
    if (all < HZ) /* as the check at each boot that finds nothing */
    {
        memset(&phase_times, 0, sizeof(phase_times));
        memset(&load_times, 0, sizeof(load_times));
        return;
    }
    char line[240];
    int len = snprintf(line, sizeof(line), "library update:");
    const char *sep = " ";
    for (int i = TAGCACHE_IMPORT_NONE + 1; i < IMPORT_PHASES; i++)
    {
        const long t = phase_times.ticks[i];
        if (!t && !phase_times.total[i])
            continue;
        if (len < (int)sizeof(line))
            len += snprintf(line + len, sizeof(line) - len, "%s%s %ld.%ld s",
                            sep, names[i], t / HZ, t % HZ * 10 / HZ);
        if (phase_times.done[i] && len < (int)sizeof(line))
            len += snprintf(line + len, sizeof(line) - len, " (%d of %d)",
                            phase_times.done[i], phase_times.total[i]);
        else if (phase_times.total[i] && len < (int)sizeof(line))
            len += snprintf(line + len, sizeof(line) - len, " (%d)",
                            phase_times.total[i]);
        sep = ", ";
    }
    health_note("%s; %ld entries", line, (long)current_tcmh.tch.entry_count);
    health_note_fat_reads("library update", names, phase_times.fat,
                          phase_times.fat_us, IMPORT_PHASES);
    /* the load's parts, for Loading Library's shares (LOAD_READ) */
    if (load_times.loads > 0)
        health_note("library load: tag files %ld ms, names sorted %ld ms,"
                    " pass %ld ms; %d load%s", load_times.tags * 1000 / HZ,
                    load_times.sort * 1000 / HZ, load_times.pass * 1000 / HZ,
                    load_times.loads, load_times.loads == 1 ? "" : "s");
    memset(&phase_times, 0, sizeof(phase_times));
    memset(&load_times, 0, sizeof(load_times));
}
#ifdef HAVE_TC_RAMCACHE
/* the database's thread is past its start: the database checked, imported if
   synced, and room taken for it in memory */
static volatile bool thread_started = false;
#endif

#ifndef __PCTOOL__

static int cmp_path_idx(const void *a, const void *b)
{
    long x = ((const struct path_name *)a)->idx_id;
    long y = ((const struct path_name *)b)->idx_id;
    return (x > y) - (x < y);
}

/* The times of the entries into their names, from the master file read in
   order through buf: the scan read the entry of each file it knew to tell
   whether the file had changed, 0.2 ms each when the database wasn't in
   memory. False unless every name got its time. *order: the names'
   order after, for the sort by hash, which puts them back in it if two
   hashes are equal: NAMES_PLACED as the file had them, their places in
   their mtimes, NAMES_BY_ENTRY by entry, none twice, else NAMES_SORTED. */
enum { NAMES_PLACED, NAMES_BY_ENTRY, NAMES_SORTED };
static bool load_build_times(struct path_name *names, long count, char *buf,
                             size_t size, int *order)
{
    struct master_header mh;
    for (long i = 0; i < count; i++)
        names[i].mtime = i;
    *order = NAMES_PLACED;
    int fd = open_master_fd(&mh, false);
    if (fd < 0)
        return false;
    sort_names_idx(names, count);
    *order = NAMES_BY_ENTRY;
    if (!sort_names_idx_distinct(names, count))
    {
        sort_names_place(names, count);
        qsort_yielding(names, count, sizeof(*names), cmp_path_idx);
        *order = NAMES_SORTED;
    }
    struct index_entry *e = (struct index_entry *)buf;
    long per = size / sizeof(struct index_entry), k = 0;
    bool ok = true;
    for (long i = 0; ok && i < mh.tch.entry_count && k < count; i += per)
    {
        long n = MIN(per, mh.tch.entry_count - i);
        if (read_index_entries(fd, e, n) != (ssize_t)(n * sizeof(*e)))
            ok = false;
        for (long j = 0; ok && j < n && k < count; j++)
        {
            if (names[k].idx_id != i + j)
                continue;
            /* the scan doesn't take a deleted one as known */
            if (e[j].flag & FLAG_DELETED)
                ok = false;
            names[k++].mtime = e[j].tag_seek[tag_mtime];
            if (k < count && names[k].idx_id <= i + j)
                ok = false; /* the same entry twice, or out of order */
        }
        yield();
    }
    close(fd);
    return ok && k == count;
}

/* reads the rest of the filename file, fd just past its header */
static void load_build_names(int fd, long entry_count)
{
    enum { CHUNK = 32768 };
    if (fd < 0 || entry_count <= 0 || tc_stat.econ)
        return;
#ifndef __PCTOOL__
    /* not while music plays and its buffer has the memory: taken, it stopped
       the music and started it again; the scan goes the slow way then */
    if ((audio_status() & AUDIO_STATUS_PLAY)
        && core_allocatable() < entry_count * sizeof(struct path_name) + CHUNK)
        return;
#endif
    int handle = core_alloc(entry_count * sizeof(struct path_name)
                            + CHUNK + TAG_MAXLEN + sizeof(struct tagfile_entry));
    if (handle <= 0)
        return;
    core_pin(handle);
    struct path_name *names = core_get_data(handle);
    char *buf = (char *)(names + entry_count);
    long count = 0;
    size_t have = 0;
    bool ok = true;
    for (;;)
    {
        ssize_t got = read(fd, buf + have, CHUNK);
        if (got < 0)
            ok = false;
        if (got <= 0)
            break;
        have += got;
        size_t pos = 0;
        while (have - pos >= sizeof(struct tagfile_entry))
        {
            /* copied: an entry needn't start on a word */
            struct tagfile_entry e;
            memcpy(&e, buf + pos, sizeof(e));
            size_t len = e.tag_length;
            const char *name = buf + pos + sizeof(e);
            if (len > TAG_MAXLEN || e.idx_id < 0 || count >= entry_count)
            {
                ok = false;
                break;
            }
            if (have - pos < sizeof(e) + len)
                break;
            /* a removed file's name is blanked */
            if (len > 0 && name[0] != '\0' && memchr(name, '\0', len))
            {
                names[count].hash = itunesdb_path_hash(name);
                names[count].idx_id = e.idx_id;
                count++;
            }
            pos += sizeof(e) + len;
        }
        if (!ok)
            break;
        memmove(buf, buf + pos, have - pos);
        have -= pos;
        yield();
    }
    lseek(fd, sizeof(struct tagcache_header), SEEK_SET);
    if (!ok || have != 0 || count == 0)
    {
        /* every name blanked, as after the check removed a renamed folder's
           songs: none to find, where reading the file through for each
           new one did */
        build_names_none = ok && have == 0;
        core_unpin(handle);
        core_free(handle);
        return;
    }
    int order;
    build_names_timed = load_build_times(names, count, buf,
                                         CHUNK + TAG_MAXLEN
                                         + sizeof(struct tagfile_entry),
                                         &order);
    /* in linear time but for a path twice, whose names go back in the
       order they had, for qsort() */
    if (order == NAMES_SORTED)
        qsort_yielding(names, count, sizeof(*names), cmp_path_name);
    else
    {
        sort_names_hash(names, count);
        if (!sort_names_hash_distinct(names, count))
        {
            if (order == NAMES_PLACED)
                sort_names_place(names, count);
            else
                sort_names_idx(names, count);
            qsort_yielding(names, count, sizeof(*names), cmp_path_name);
        }
    }
    core_unpin(handle);
    core_shrink(handle, names, count * sizeof(struct path_name));
    build_names_handle = handle;
    build_names_count = count;
}

static void free_build_names(void)
{
    build_names_timed = false;
    build_names_in_ram = false;
    build_names_none = false;
    if (build_names_handle > 0)
        core_free(build_names_handle);
    build_names_handle = 0;
    build_names_count = 0;
    if (build_masterfd >= 0)
        close(build_masterfd);
    build_masterfd = -1;
}

/* the index of the database's entry for the file at path, whose hash is
   this, or -1, and its time when *timed */
static long find_known_file(const char *path, uint64_t hash, uint32_t *mtime,
                            bool *timed)
{
    *timed = false;
    if (build_names_in_ram || build_names_none)
        return -1; /* not in memory, or no name to find: new */
    if (build_names_handle <= 0)
        return filenametag_fd >= 0 ? find_entry_disk(path, false) : -1;
    *timed = build_names_timed;
    return find_path_hash(build_names_handle, build_names_count, hash, mtime);
}
#endif /* !__PCTOOL__ */


#ifdef TAGCACHE_RESTORE
#define RESTORE_MAGIC 0x4f445752 /* "RWDO" */
struct restore_mark {
    uint32_t magic;
    /* of the iTunesDB the old counts were imported from, 0 if none */
    uint32_t db_size, db_mtime;
    int32_t serial, commitid;
};
static struct restore_mark restore_from;
static bool restore_pending;

/* same set as resurrect_take() */
static const unsigned char restore_tags[] = {
    tag_playcount, tag_rating, tag_playtime, tag_lastplayed, tag_commitid,
    tag_lastelapsed, tag_lastoffset, tag_dateadded
};
#define RESTORE_TAGS ARRAYLEN(restore_tags)

/* every live entry, zeros too: a rating cleared on the iPod stays cleared */
struct restore_entry {
    uint64_t hash;
    int32_t value[RESTORE_TAGS];
};
#define RESTORE_CHUNK 32768
static int restore_handle;
static long restore_count;
/* the same iTunesDB as the old import, or none: the old counts are right */
static bool restore_finder;

/* a restorable master of another format, its header as this format's; the
   layout must match the file size; native byte order only */
static bool old_master(int fd, struct master_header *mh)
{
    const int32_t min_entry = (tag_lastoffset + 2) * sizeof(int32_t);
    const int32_t old_header = offsetof(struct master_header, header_size);
    memset(mh, 0, sizeof(*mh));
    const ssize_t got = read(fd, mh, sizeof(*mh));
    const uint32_t magic = mh->tch.magic;
    if ((magic == TAGCACHE_MAGIC_ROCKWHEEL || magic == TAGCACHE_MAGIC_ROCKBOX)
        && got >= old_header)
    {
        /* without the sizes, whose words are the first entry's */
        mh->header_size = old_header;
        mh->entry_size = min_entry;
    }
    else if ((magic & ~0xffu) != (TAGCACHE_MAGIC & ~0xffu)
             || magic == TAGCACHE_MAGIC || got != sizeof(*mh)
             || mh->header_size < (int32_t)sizeof(*mh))
        return false;
    const off_t size = ffilesize(fd);
    return mh->entry_size >= min_entry
        && mh->entry_size % sizeof(int32_t) == 0
        && mh->entry_size <= RESTORE_CHUNK && mh->tch.entry_count >= 0
        && size >= mh->header_size
        && mh->tch.entry_count <= (size - mh->header_size) / mh->entry_size
        && size == mh->header_size + (off_t)mh->tch.entry_count * mh->entry_size;
}

static void restore_read_mark(void)
{
    memset(&restore_from, 0, sizeof(restore_from));
    const int fd = open_db_fd(TAGCACHE_FILE_OLD_MARK, O_RDONLY);
    restore_pending = fd >= 0;
    if (fd < 0)
        return;
    /* unreadable: Finder counts from iTunesDB */
    if (read(fd, &restore_from, sizeof(restore_from)) != sizeof(restore_from)
        || restore_from.magic != RESTORE_MAGIC)
        memset(&restore_from, 0, sizeof(restore_from));
    close(fd);
}

bool tagcache_restore_finder(void)
{
    return restore_pending && restore_finder;
}

bool tagcache_restoring(void)
{
    return restore_pending;
}

static bool restoring(void)
{
    return restore_pending;
}

static int cmp_restore(const void *a, const void *b)
{
    const uint64_t x = ((const struct restore_entry *)a)->hash;
    const uint64_t y = ((const struct restore_entry *)b)->hash;
    return (x > y) - (x < y);
}

static void restore_hash_names(uint64_t *hashes, long entries, char *buf)
{
    memset(hashes, 0, entries * sizeof(*hashes));
    const int fd = open_db_fd(TAGCACHE_FILE_OLD_NAMES, O_RDONLY);
    if (fd < 0)
        return;
    size_t have = 0;
    bool ok = lseek(fd, sizeof(struct tagcache_header), SEEK_SET)
              == sizeof(struct tagcache_header);
    while (ok)
    {
        const ssize_t got = read(fd, buf + have, RESTORE_CHUNK);
        if (got <= 0)
            break;
        have += got;
        size_t pos = 0;
        while (have - pos >= sizeof(struct tagfile_entry))
        {
            /* copied: an entry needn't start on a word */
            struct tagfile_entry e;
            memcpy(&e, buf + pos, sizeof(e));
            const size_t len = e.tag_length;
            const char *name = buf + pos + sizeof(e);
            if (len > TAG_MAXLEN)
            {
                ok = false;
                break;
            }
            if (have - pos < sizeof(e) + len)
                break;
            /* a removed file's name is blanked; one past the entries is of a
               commit cut short */
            if (e.idx_id >= 0 && e.idx_id < entries && len > 0
                && name[0] != '\0' && memchr(name, '\0', len))
                hashes[e.idx_id] = itunesdb_path_hash(name);
            pos += sizeof(e) + len;
        }
        memmove(buf, buf + pos, have - pos);
        have -= pos;
        yield();
    }
    close(fd);
}

/* the old master's live entries with a name into table, only those with
   statistics if stats_only; how many, 0 on a read error; NULL counts only */
static long restore_read_entries(int fd, const struct master_header *mh,
                                 const uint64_t *hashes, char *buf,
                                 struct restore_entry *table, bool stats_only)
{
    const long per = RESTORE_CHUNK / mh->entry_size;
    const int flag = mh->entry_size / sizeof(int32_t) - 1;
    long n = 0;
    if (lseek(fd, mh->header_size, SEEK_SET) != mh->header_size)
        return 0;
    for (long i = 0; i < mh->tch.entry_count; i += per)
    {
        const long k = MIN(per, mh->tch.entry_count - i);
        if (read(fd, buf, k * mh->entry_size) != (ssize_t)(k * mh->entry_size))
            return 0;
        for (long j = 0; j < k; j++)
        {
            const int32_t *e = (const int32_t *)(buf + j * mh->entry_size);
            if ((e[flag] & FLAG_DELETED) || hashes[i + j] == 0)
                continue;
            struct restore_entry r = { .hash = hashes[i + j] };
            bool any = false;
            for (unsigned t = 0; t < RESTORE_TAGS; t++)
            {
                /* a tag past an older format's entry, as the date added of
                   format 1's, is none: not its flags or the next entry */
                if (restore_tags[t] < flag)
                    r.value[t] = e[restore_tags[t]];
                /* nearly every song has a date added: those with plays
                   or ratings are the ones kept */
                any |= r.value[t] != 0 && restore_tags[t] != tag_dateadded;
            }
            if (stats_only && !any)
                continue;
            if (table)
                table[n] = r;
            n++;
        }
        yield();
    }
    return n;
}

/* Songs a sync moved, by the import's list: their entries under the new
   path's hash, one move each. The list is sorted by the old hash
   (sort_moved_list()), as the table: one walk. */
static bool restore_moved(struct restore_entry *table, long count)
{
    const int fd = open(ITUNESDB_MOVED_LIST, O_RDONLY);
    if (fd < 0)
        return false;
    struct itunesdb_moved m[16];
    long at = 0;
    bool moved = false;
    ssize_t got;
    while ((got = read(fd, m, sizeof(m))) >= (ssize_t)sizeof(m[0]))
    {
        for (int k = 0; k < got / (ssize_t)sizeof(m[0]); k++)
        {
            while (at < count && table[at].hash < m[k].old_hash)
                at++;
            m[k].path[sizeof(m[k].path) - 1] = '\0';
            for (; at < count && table[at].hash == m[k].old_hash; at++)
            {
                table[at].hash = itunesdb_path_hash(m[k].path);
                moved = true;
            }
        }
    }
    close(fd);
    return moved;
}

/* only for the import's scan, never while music plays: false makes the scan
   wait. Short of memory, only the songs with statistics; then none. */
static bool restore_load(void)
{
    if (!restore_pending || import_phase != TAGCACHE_IMPORT_SCANNING)
        return true;
    if (audio_status() & AUDIO_STATUS_PLAY)
        return false;
    uint32_t size, mtime;
    restore_finder = !itunesdb_stamp(&size, &mtime)
                     || (size == restore_from.db_size
                         && mtime == restore_from.db_mtime);
    struct master_header mh;
    const int fd = open_db_fd(TAGCACHE_FILE_OLD_MASTER, O_RDONLY);
    if (fd < 0)
        return true;
    const long entries = old_master(fd, &mh) ? mh.tch.entry_count : 0;
    const int names = entries > 0 ?
        core_alloc(entries * sizeof(uint64_t) + RESTORE_CHUNK + TAG_MAXLEN
                   + sizeof(struct tagfile_entry)) : 0;
    bool stats_only = false, lost = entries > 0 && names <= 0;
    if (names > 0)
    {
        core_pin(names);
        uint64_t *hashes = core_get_data(names);
        char *buf = (char *)(hashes + entries);
        restore_hash_names(hashes, entries, buf);
        restore_handle = core_alloc(entries * sizeof(struct restore_entry));
        if (restore_handle <= 0)
        {
            stats_only = true;
            const long n = restore_read_entries(fd, &mh, hashes, buf, NULL,
                                                true);
            restore_handle = n > 0 ?
                core_alloc(n * sizeof(struct restore_entry)) : 0;
            lost = n > 0 && restore_handle <= 0;
        }
        if (restore_handle > 0)
        {
            core_pin(restore_handle);
            struct restore_entry *table = core_get_data(restore_handle);
            restore_count = restore_read_entries(fd, &mh, hashes, buf, table,
                                                 stats_only);
            qsort_yielding(table, restore_count, sizeof(*table), cmp_restore);
            /* with the same iTunesDB, the old database has every move */
            if (!restore_finder && restore_moved(table, restore_count))
                qsort_yielding(table, restore_count, sizeof(*table),
                               cmp_restore);
            core_shrink(restore_handle, table,
                        MAX(restore_count, 1) * sizeof(*table));
            core_unpin(restore_handle);
        }
        core_unpin(names);
        core_free(names);
    }
    close(fd);
    if (lost)
        logf("no memory for the old statistics: not restored");
    return true;
}

static void restore_free(void)
{
    if (restore_handle > 0)
        core_free(restore_handle);
    restore_handle = 0;
    restore_count = 0;
}

/* Finder songs' counts and ratings too: the import after sets them, from what
   Finder hasn't had of them */
static void restore_apply(uint64_t hash, struct temp_file_entry *entry)
{
    if (restore_handle <= 0)
        return;
    struct restore_entry *table = core_get_data_pinned(restore_handle);
    struct restore_entry old;
    long lo = 0, hi = restore_count - 1, found = -1;
    while (lo <= hi && found < 0)
    {
        const long mid = (lo + hi) / 2;
        if (table[mid].hash == hash)
            found = mid;
        else if (table[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    if (found >= 0)
        old = table[found];
    core_put_data_pinned(table);
    if (found < 0)
        return;
    entry->flag |= FLAG_RESTORED;
    for (unsigned i = 0; i < RESTORE_TAGS; i++)
    {
        const int tag = restore_tags[i];
        /* a Finder song's is iTunesDB's */
        if (tag == tag_dateadded)
        {
            if (!entry->tag_offset[tag])
                entry->tag_offset[tag] = old.value[i];
            continue;
        }
        entry->tag_offset[tag] = old.value[i];
        if (old.value[i])
            entry->flag |= FLAG_DIRTYNUM;
    }
}

/* go on from the old numbers so caches of the old database go stale */
static void restore_numbers(struct master_header *mh)
{
    if (!restore_pending)
        return;
    mh->serial = restore_from.serial;
    mh->commitid = restore_from.commitid;
}



#endif /* TAGCACHE_RESTORE */

static int month_days(int year, int month)
{
    static const unsigned char days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))
        return 29;
    return days[month - 1];
}

/* the number n digits at s write, or -1 if they aren't all digits */
static int date_digits(const char *s, int n)
{
    int value = 0;
    for (int i = 0; i < n; i++)
    {
        if (s[i] < '0' || s[i] > '9')
            return -1;
        value = value * 10 + s[i] - '0';
    }
    return value;
}

/* true if only spaces follow, or with time an ISO time first, as
   "T07:00:00Z" or " 07:00" */
static bool date_ends(const char *s, bool time)
{
    if (time && (*s == 'T' || *s == ' ') && date_digits(s + 1, 2) >= 0
        && s[3] == ':' && date_digits(s + 4, 2) >= 0)
    {
        s += 6;
        while (*s && strchr("0123456789:.+-Z", *s))
            s++;
    }
    while (*s == ' ')
        s++;
    return !*s;
}

/* Text written as yyyy-mm-dd, yyyy/mm/dd or yyyymmdd, any with a time after
   it, or as yyyy-mm, of a year 1000-2999 that the parser took (all of it, as
   atoi() takes yyyymmdd, or none): the date and its year, or the year alone
   where no such date can be, as 2019-02-29. Other text keeps the parser's
   year, but a number past four digits, which is none. */
void tagcache_song_date(long *year, long *date, const char *text)
{
    int y = -1, m = 0, d = 0;
    bool written = false;    /* as a date */
    bool month_only = false; /* as yyyy-mm */
    bool ends = true;        /* with nothing after it but a time */
    *date = 0;
    if (text)
    {
        while (*text == ' ')
            text++;
        y = date_digits(text, 4);
        const char sep = y >= 0 ? text[4] : '\0';
        if ((sep == '-' || sep == '/') && (m = date_digits(text + 5, 2)) >= 0)
        {
            if (text[7] == sep && (d = date_digits(text + 8, 2)) >= 0)
            {
                written = true;
                ends = date_ends(text + 10, true);
            }
            else if (sep == '-')
            {
                d = 0;
                written = month_only = true;
                ends = date_ends(text + 7, false);
            }
        }
        else if (y >= 0 && (m = date_digits(text + 4, 2)) >= 0
                 && (d = date_digits(text + 6, 2)) >= 0)
        {
            written = true;
            ends = date_ends(text + 8, true);
        }
    }
    const long ymd = y * 10000L + m * 100 + d;
    if (written && y >= 1000 && y <= 2999
        && (*year == 0 || *year == y || *year == ymd))
    {
        *year = y;
        if (ends && m >= 1 && m <= 12
            && (month_only || (d >= 1 && d <= month_days(y, m))))
            *date = ymd;
    }
    else if (*year >= 10000)
        *year = 0;
}

void tagcache_date_text(char *buf, size_t size, long date)
{
    if (date % 100)
        snprintf(buf, size, "%04ld-%02ld-%02ld", date / 10000, date / 100 % 100,
                 date % 100);
    else
        snprintf(buf, size, "%04ld-%02ld", date / 10000, date / 100 % 100);
}

/* GCC 3.4.6 for Coldfire can choose to inline this function. Not a good
 * idea, as it uses lots of stack and is called from a recursive function
 * (check_dir).
 */
#ifndef __PCTOOL__
/* the tag files retag_differs() reads, for the database not in memory:
   open for the whole scan, as it may compare every song, closed after it
   (do_tagcache_build()); -2 for one not opened yet, -1 for one that can't
   be (fd 0 is a file on the iPod) */
static int retag_fds[TAG_COUNT];

static void retag_fds_close(void)
{
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (retag_fds[tag] >= 0)
            close(retag_fds[tag]);
        retag_fds[tag] = -2;
    }
}

/* the string of tag the entry idx has, in memory if the database is there
   (idx then memory's, as get_index() gives it), else from its file; false if
   it can't be read */
static bool entry_string(const struct index_entry *idx, int tag, char *buf,
                         int size)
{
    const int32_t seek = idx->tag_seek[tag];
    if (seek < 0)
        return false;
#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache)
    {
        /* copied without a yield, as retrieve() reads it */
        const struct tagfile_entry *ep =
            (const struct tagfile_entry *)&tcramcache.hdr->tags[tag][seek];
        strmemccpy(buf, ep->tag_data, size);
        return true;
    }
#endif
    struct tagcache_header tch;
    struct tagfile_entry tfe;
    if (retag_fds[tag] == -2)
    {
        /* opened once: MAX() would open it again and leak the first */
        const int opened = open_tag_fd(&tch, tag, false);
        retag_fds[tag] = opened >= 0 ? opened : -1;
    }
    const int fd = retag_fds[tag];
    return fd >= 0 && lseek(fd, seek, SEEK_SET) == seek
        && read_tagfile_entry_and_tag(fd, &tfe, buf, size) <= e_SUCCESS_LEN_ZERO;
}

/* Whether the tags iTunesDB has now for the Finder song at path, unchanged
   on the disk, differ from those its entry idx_id has: its record's
   (itunesdb_has_record()), as add_tagcache() would write them, against
   the entry's, in memory or on the disk. id3 is the scan's room for them. A
   string that can't be read differs: the song is added again with them, its
   statistics kept (carry_numbers()). The explicit mark alone differing, as
   an older firmware left it unread, is RETAG_MARK: set in its entry where it
   is (index_flag_set()). */
enum { RETAG_SAME, RETAG_TAGS, RETAG_MARK };
static int NO_INLINE retag_differs(int idx_id, int masterfd, uint64_t hash,
                                   struct mp3entry *id3)
{
    /* a string as long as there are, with its file's padding */
    static char buf[TAG_MAXLEN + TAGFILE_ENTRY_CHUNK_LENGTH + 1];
    struct index_entry idx;
    struct tagcache_runtime rt;
    long date, added;
    if (!get_index(masterfd, idx_id, &idx, true)
        || !itunesdb_get_metadata(hash, id3, &rt, &date, &added))
        return RETAG_SAME;
    const bool has_artist = id3->artist && id3->artist[0];
    const char *albumartist = id3->albumartist;
    if (has_artist && (!albumartist || !albumartist[0]))
        albumartist = id3->artist;
    const char *const want[] = {
        id3->title, id3->artist, id3->album, id3->genre_string,
        id3->composer, id3->comment, albumartist, id3->grouping
    };
    static const unsigned char tags[] = {
        tag_title, tag_artist, tag_album, tag_genre, tag_composer,
        tag_comment, tag_albumartist, tag_grouping
    };
    for (unsigned k = 0; k < ARRAYLEN(tags); k++)
    {
        /* as check_if_empty() writes it */
        const char *w = want[k] && want[k][0] ? want[k] : UNTAGGED;
        const size_t len = MIN(strlen(w), (size_t)TAG_MAXLEN);
        /* Case too: a name of a tag the commit keeps once for all its cases
           (tempbuf_insert()) has the case of one of them, and a song of
           another is added again, once, to no change; but a name all its
           songs have in another case now is taken so. */
        if (!entry_string(&idx, tags[k], buf, sizeof(buf))
            || strlen(buf) != len || memcmp(buf, w, len))
            return RETAG_TAGS;
    }
    if (idx.tag_seek[tag_tracknumber] != id3->tracknum
        || idx.tag_seek[tag_discnumber] != id3->discnum)
        return RETAG_TAGS;
    return ((idx.flag & FLAG_EXPLICIT) != 0)
           != (id3->advisory == ID3_ADVISORY_EXPLICIT) ? RETAG_MARK : RETAG_SAME;
}

/* The statistics of a file's old entry, old, for the one the scan adds
   again for it: the same as if it hadn't been, so that the import after
   (itunesdb.c update_entry(), unsent_make()) finds no count or rating made
   on the iPod where none was, and loses no play it hasn't sent, nor a
   place. Kept by the commit as they are, its commit id too (FLAG_RESTORED);
   the date it was added is the new entry's only where the old one has
   none. */
static void carry_numbers(struct temp_file_entry *entry,
                          const struct index_entry *old)
{
    static const unsigned char tags[] = {
        tag_playcount, tag_rating, tag_playtime, tag_lastplayed, tag_commitid,
        tag_lastelapsed, tag_lastoffset
    };
    for (unsigned i = 0; i < ARRAYLEN(tags); i++)
        entry->tag_offset[tags[i]] = old->tag_seek[tags[i]];
    if (old->tag_seek[tag_dateadded])
        entry->tag_offset[tag_dateadded] = old->tag_seek[tag_dateadded];
    entry->flag = (entry->flag & ~FLAG_DIRTYNUM) | FLAG_RESTORED
                  | (old->flag & FLAG_DIRTYNUM);
}

/* A file whose tags a parser never returns from, crashing or looping, was
   met again by the scan at every boot after: a scan's checkpoint keeps only
   files that returned, so the library was never finished. The reading of
   each file is marked where a reset (Menu+Select, from a crash's screen or
   in a hang) leaves the memory as it was: the crash record's reserve
   (panic_record_spare()), in three copies voted bit by bit, as a reset
   flips a few of its bits; in the simulator, a file, which the host keeps
   when the process is killed. Nothing goes to the disk for each file.
   A boot that finds the mark set, of this firmware, lists that file in
   TAGCACHE_FILE_SKIPPED, by its path's hash, size and time, at once if the
   crash record it logged is the database thread's; else only at the second
   boot in a row that ended in its reading (strikes), as a user's reset can
   come while a sound file is read. The scans leave a listed file out until
   it changes, or UNREADABLE_PARSERS does; another firmware keeps the list.
   The marked file's reading returning, a boot ending outside a reading, or
   a power-off, which the memory doesn't keep, starts the count again. */
#define TAGCACHE_FILE_SKIPPED "database_skipped.tcd"
#define SCAN_MARK_MAGIC       0x4b4d5752 /* "RWMK" */
#define SCAN_SKIP_MAGIC       0x4b535752 /* "RWSK" */
#define SCAN_MARK_COPIES      3
/* the oldest goes for one more; so the list's file is at most 12 + 32 * 16
   bytes, 524 */
#define SCAN_SKIP_MAX         32

struct scan_file
{
    uint32_t hash[2];   /* itunesdb_path_hash() */
    uint32_t size;
    uint32_t mtime;
};

struct scan_mark
{
    uint32_t magic;
    struct scan_file file;
    uint32_t afmt;
    uint32_t firmware;  /* scan_firmware() */
    uint32_t strikes;   /* boots in a row that ended in its reading */
    uint32_t sum;       /* crc_32() of the fields before it */
};

struct scan_skip_header
{
    uint32_t magic;
    /* UNREADABLE_PARSERS. An older list has its firmware's crc_32() of
       rbversion here: its files are read again once (scan_guard_boot()),
       as at any firmware's change before. */
    uint32_t parsers;
    uint32_t count;
};

static struct scan_file scan_skips[SCAN_SKIP_MAX];
static int scan_skip_count;
/* the file whose reading the last boot ended in, once: its next is the
   second strike */
static struct scan_file scan_suspect;
static bool scan_suspect_set, scan_reading_suspect;
#ifdef SIMULATOR
#define SCAN_MARK_SIM_FILE "database_mark.sim"
static int scan_mark_fd = -1;
#elif defined(HAVE_PANIC_RECORD)
static struct scan_mark *scan_mark_area; /* uncached, NULL for none */
#endif

static void scan_mark_put(const struct scan_mark *m)
{
#ifdef SIMULATOR
    if (scan_mark_fd >= 0 && lseek(scan_mark_fd, 0, SEEK_SET) == 0)
        write(scan_mark_fd, m, sizeof(*m));
#elif defined(HAVE_PANIC_RECORD)
    for (int i = 0; scan_mark_area && i < SCAN_MARK_COPIES; i++)
        scan_mark_area[i] = *m;
#else
    (void)m;
#endif
}

/* the mark the last boot left, if it is whole */
static bool scan_mark_get(struct scan_mark *m)
{
#ifdef SIMULATOR
    if (scan_mark_fd < 0 || lseek(scan_mark_fd, 0, SEEK_SET) != 0
        || read(scan_mark_fd, m, sizeof(*m)) != sizeof(*m))
        return false;
#elif defined(HAVE_PANIC_RECORD)
    if (!scan_mark_area)
        return false;
    const uint32_t *a = (const uint32_t *)&scan_mark_area[0];
    const uint32_t *b = (const uint32_t *)&scan_mark_area[1];
    const uint32_t *c = (const uint32_t *)&scan_mark_area[2];
    uint32_t *out = (uint32_t *)m;
    for (unsigned int i = 0; i < sizeof(*m) / sizeof(*out); i++)
        out[i] = (a[i] & b[i]) | (a[i] & c[i]) | (b[i] & c[i]);
#else
    (void)m;
    return false;
#endif
    return m->magic == SCAN_MARK_MAGIC
           && m->sum == crc_32(m, offsetof(struct scan_mark, sum), 0xffffffff);
}

static void scan_mark_clear(void)
{
    static const struct scan_mark none;
    scan_mark_put(&none);
}

static uint32_t scan_firmware(void)
{
    return crc_32(rbversion, strlen(rbversion), 0xffffffff);
}

static void scan_skips_write(void)
{
    if (scan_skip_count == 0)
    {
        remove_db_file(TAGCACHE_FILE_SKIPPED);
        return;
    }
    const struct scan_skip_header h = {
        SCAN_SKIP_MAGIC, UNREADABLE_PARSERS, scan_skip_count
    };
    const ssize_t size = scan_skip_count * sizeof(scan_skips[0]);
    const int fd = open_db_fd(TAGCACHE_FILE_SKIPPED,
                              O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return;
    const bool written = write(fd, &h, sizeof(h)) == sizeof(h)
                         && write(fd, scan_skips, size) == size;
    if (close(fd) < 0 || !written)
        health_note("scan: list of the files left out not written");
}

/* At boot, before the database's thread: the files left out, and the mark
   the last boot left as it ended in the reading of a file's tags */
static void scan_guard_boot(void)
{
    struct scan_skip_header h;
    int fd = open_db_fd(TAGCACHE_FILE_SKIPPED, O_RDONLY);
    if (fd >= 0)
    {
        const bool whole = read(fd, &h, sizeof(h)) == sizeof(h)
            && h.magic == SCAN_SKIP_MAGIC && h.count <= SCAN_SKIP_MAX
            && read(fd, scan_skips, h.count * sizeof(scan_skips[0]))
               == (ssize_t)(h.count * sizeof(scan_skips[0]));
        close(fd);
        if (whole && h.parsers == UNREADABLE_PARSERS)
            scan_skip_count = h.count;
        else
        {
            if (whole)
                health_note("scan: %lu files left out are read again, by"
                            " other parsers", (unsigned long)h.count);
            remove_db_file(TAGCACHE_FILE_SKIPPED);
        }
    }

#ifdef SIMULATOR
    scan_mark_fd = open_db_fd(SCAN_MARK_SIM_FILE, O_RDWR | O_CREAT);
#elif defined(HAVE_PANIC_RECORD)
    size_t room;
    void *spare = panic_record_spare(&room);
    if (room >= SCAN_MARK_COPIES * sizeof(struct scan_mark))
        scan_mark_area = spare;
#endif
    struct scan_mark m;
    if (!scan_mark_get(&m))
        return;
    scan_mark_clear();
    /* the list outlives a firmware, but not a mark of another's: a reset
       to install one, as into disk mode, can come during a reading, and a
       firmware counts its own strikes */
    if (m.firmware != scan_firmware())
        return;
    const char *what = m.afmt < AFMT_NUM_CODECS ? audio_formats[m.afmt].label
                                                : "?";
    const char *thread = crash_log_boot_thread();
    const bool crashed = thread && !strcmp(thread, tagcache_thread_name);
    if (!crashed && m.strikes < 2)
    {
        scan_suspect = m.file;
        scan_suspect_set = true;
        health_note("scan: %s file of %lu bytes: reading its tags didn't end"
                    " at the last boot (%s); left out if it happens again",
                    what, (unsigned long)m.file.size,
                    thread ? "another thread's crash" : "a reset");
        return;
    }
    int i = 0;
    while (i < scan_skip_count
           && memcmp(&scan_skips[i], &m.file, sizeof(m.file)))
        i++;
    if (i == scan_skip_count)
    {
        if (scan_skip_count == SCAN_SKIP_MAX)
            memmove(&scan_skips[0], &scan_skips[1],
                    --scan_skip_count * sizeof(scan_skips[0]));
        scan_skips[scan_skip_count++] = m.file;
    }
    scan_skips_write();
    health_note("scan: %s file of %lu bytes left out until it changes:"
                " reading its tags %s", what, (unsigned long)m.file.size,
                crashed ? "crashed the database's thread"
                        : "didn't end at the last two boots");
}

/* Before a file's tags are read in the scan: false if the file is left out;
   else its reading marked until scan_guard_end() */
static bool scan_guard_begin(uint64_t hash, int afmt, off_t size,
                             unsigned long mtime)
{
    struct scan_mark m = {
        .magic = SCAN_MARK_MAGIC,
        .file = { { hash, hash >> 32 }, size, mtime },
        .afmt = afmt,
    };
    for (int i = 0; i < scan_skip_count; i++)
    {
        if (scan_skips[i].hash[0] != m.file.hash[0]
            || scan_skips[i].hash[1] != m.file.hash[1])
            continue;
        if (scan_skips[i].size == m.file.size
            && scan_skips[i].mtime == m.file.mtime)
        {
            health_note("scan: %s file of %lu bytes left out, as reading its"
                        " tags didn't end at an earlier boot",
                        audio_formats[afmt].label, (unsigned long)size);
            return false;
        }
        /* changed since: read again, as any file; the rest in their order,
           the oldest first */
        memmove(&scan_skips[i], &scan_skips[i + 1],
                (--scan_skip_count - i) * sizeof(scan_skips[0]));
        scan_skips_write();
        break;
    }
    scan_reading_suspect = scan_suspect_set
        && !memcmp(&m.file, &scan_suspect, sizeof(m.file));
    m.firmware = scan_firmware();
    m.strikes = scan_reading_suspect ? 2 : 1;
    m.sum = crc_32(&m, offsetof(struct scan_mark, sum), 0xffffffff);
    scan_mark_put(&m);
    return true;
}

static void scan_guard_end(void)
{
    scan_mark_clear();
    /* it returned this time */
    if (scan_reading_suspect)
        scan_suspect_set = scan_reading_suspect = false;
}

/* A flag of an entry where it is, on the disk and in memory, without its
   numbers, which the database's thread alone changes, as it does this: the
   entry's place in the master file read and written again. False if it
   couldn't be */
static bool index_flag_set(int idx_id, int flag, bool on)
{
    struct master_header mh;
    struct index_entry idx;
    const int fd = open_master_fd(&mh, true);
    if (fd < 0)
        return false;
    bool ok = get_index(fd, idx_id, &idx, false);
    if (ok && ((idx.flag & flag) != 0) != on)
    {
        idx.flag = on ? idx.flag | flag : idx.flag & ~flag;
        const off_t at = idx_id * sizeof(struct index_entry)
                         + sizeof(struct master_header);
        ok = lseek(fd, at, SEEK_SET) == at
             && write_index_entries(fd, &idx, 1) == sizeof(struct index_entry);
    }
    close(fd);
#ifdef HAVE_TC_RAMCACHE
    if (ok && tc_stat.ramcache && tcramcache.hdr
        && idx_id < current_tcmh.tch.entry_count)
    {
        struct index_entry *ram = &tcramcache.hdr->indices[idx_id];
        ram->flag = on ? ram->flag | flag : ram->flag & ~flag;
        if (flag & FLAG_DELETED)
            entries_changed();
    }
#endif
    return ok;
}

/* A song's tags read, in the check's units: an estimate, not a
   measurement. On an iPod Video a check read three new songs and went
   through 23,000 entries in 0.6 s, and its pass over Finder's 14,000 songs
   took about 3 s more (health.log, 2026-12-07), some 70 us an entry, so a
   read of at most 0.2 s is worth up to some 2,900 entries: 1000 is a weight
   chosen below that bound */
#define CHECK_READ_UNITS 1000

/* The check's walk past a song, by units, and the read of the one before
   it, if any, now over: none during a sync's scan */
static void check_bar_step(int units)
{
    if (!scan_outside)
        return;
    import_done = MIN(import_done + check_read_owed + units, check_synced_at);
    check_read_owed = 0;
}

/* and the tags of the song it is at read: counted as it goes on, the read
   then over, not before; the bar of a last song's long parse waits short of
   its end */
static void check_bar_read(void)
{
    if (scan_outside)
        check_read_owed = CHECK_READ_UNITS;
}

/* The check's bar planned as its first pass starts, without a folder read:
   the passes by the database's entries; the walk by the songs its
   fingerprint's walk met outside Finder's folder (fp_outside_songs()), or
   else those the database has there; and the reads by the songs met that
   the database doesn't have, or by all of them where each is read once for
   its marks (compilations_due, advisories_due), and by those part of a
   compilation read for their album artists (albumartists.due), as the
   database in memory counts them. Past the plan, read too:
   songs changed in place; songs moved or renamed outside Finder's folder,
   their old entries counted as known here, before the first pass drops them;
   and an import's songs without the fingerprint's count. For those reads
   the bar waits at the walk's end, short of Finder's folder. The walk of
   Finder's folder in the dircache (synced_walk()) by the songs the database
   has there, its files as they were synced. */
static void check_bar_plan(void)
{
    const int entries = current_tcmh.tch.entry_count;
    int known = -1, finder = 0, compilations = 0;
#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache && tcramcache.hdr && ram_kinds_count > 0)
    {
        const uint8_t *kinds = ram_kinds();
        const long n = MIN(current_tcmh.tch.entry_count, ram_kinds_count);
        known = 0;
        for (long i = 0; i < n; i++)
        {
            if (tcramcache.hdr->indices[i].flag & FLAG_DELETED)
                continue;
            if (kinds[i] & RAM_KIND_OUTSIDE)
            {
                known++;
                compilations += !!(kinds[i] & RAM_KIND_COMPILATION);
            }
            else
                finder++;
        }
    }
#endif
#if !defined(HAVE_DIRCACHE) || !defined(HAVE_TC_RAMCACHE)
    finder = 0; /* no such walk */
#endif
    int songs = -1;
#ifdef TAGCACHE_FINGERPRINT
    songs = fp_outside_songs();
#endif
    const bool counted = songs >= 0;
    if (!counted)
        songs = MAX(known, 0);
    const int reads = !db_file_exists(TAGCACHE_FILE_COMPILATIONS)
                      || !db_file_exists(TAGCACHE_FILE_ADVISORIES) ? songs
                      : (counted && known >= 0 ? MAX(songs - known, 0) : 0)
                        + (!db_file_exists(TAGCACHE_FILE_ALBUMARTISTS)
                           ? compilations : 0);
    check_walk_at = entries;
    check_synced_at = entries + songs + reads * CHECK_READ_UNITS;
    check_pass_at = check_synced_at + finder;
    check_read_owed = 0;
    import_done = 0;
    import_total = check_pass_at + entries;
}

/* The compilation mark, the explicit mark and the copyright of a song outside
   Finder's folder the database had before they were read, from its tags,
   once (compilations_due, advisories_due); and, of one marked part of a
   compilation, whether its album artist is given (albumartists.due), which
   alone reads those songs only: the marks in its entry where it is, on the
   disk and in memory, if it has them, and the copyright noted
   (album_copyright_scan_song()). id3 is the scan's room for the tags */
static void compilation_read(int idx_id, const char *path, int afmt,
                             struct mp3entry *id3, off_t size,
                             unsigned long mtime, int masterfd)
{
    if ((!compilations_due && !advisories_due && !albumartists.due)
        || itunesdb_synced_path(path))
        return;
    struct index_entry idx;
    const bool marked = albumartists.due
                        && get_index(masterfd, idx_id, &idx, true)
                        && (idx.flag & FLAG_COMPILATION)
                        && !(idx.flag & FLAG_ALBUMARTIST);
    if (!compilations_due && !advisories_due && !marked)
        return;
    /* the check's bar steps by the songs whose tags it reads */
    check_bar_read();
    const uint64_t hash = itunesdb_path_hash(path);
    if (!scan_guard_begin(hash, afmt, size, mtime))
        return;
    const bool got = get_metadata_afmt(id3, -1, path, afmt,
                                       METADATA_EXCLUDE_ID3_PATH
                                       | (advisories_due ? METADATA_COPYRIGHT
                                                         : 0));
    scan_guard_end();
    if (!got)
        return;
    if (advisories_due)
    {
        if (id3->advisory == ID3_ADVISORY_EXPLICIT
            && !index_flag_set(idx_id, FLAG_EXPLICIT, true))
            advisories_lost = true;
        album_copyright_scan_song(hash, mtime, id3->copyright);
    }
    bool compilation = marked;
    if (compilations_due && id3->compilation)
    {
        struct master_header mh;
        const int fd = open_master_fd(&mh, true);
        if (fd >= 0 && get_index(fd, idx_id, &idx, false)
            && !(idx.flag & FLAG_COMPILATION))
        {
            idx.flag |= FLAG_COMPILATION;
            if (write_index(fd, idx_id, &idx))
            {
#ifdef HAVE_TC_RAMCACHE
                uint8_t *kind = ram_kinds_byte(idx_id);
                if (kind)
                    *kind |= RAM_KIND_COMPILATION;
                /* by the songs' marks until the table of albums is made
                   again */
                compilation_albums = false;
#endif
                compilations_found++;
                compilation = true;
            }
        }
        if (fd >= 0)
            close(fd);
    }
    if (!albumartists.due || !compilation || !id3->albumartist
        || !id3->albumartist[0])
        return;
    if (!index_flag_set(idx_id, FLAG_ALBUMARTIST, true))
    {
        albumartists.lost = true;
        return;
    }
#ifdef HAVE_TC_RAMCACHE
    /* never marked by iTunesDB, outside Finder's folder */
    uint8_t *kind = ram_kinds_byte(idx_id);
    if (kind && !(*kind & RAM_KIND_MARKED))
        *kind |= RAM_KIND_ALBUMARTIST;
    compilation_albums = false;
#endif
    albumartists.found++;
}
#endif

static void NO_INLINE add_tagcache(char *path, unsigned long mtime,
                                   off_t size)
{
    #define ADD_TAG(entry, tag, data) \
        /* Adding tag */                              \
        entry.tag_length[tag] = check_if_empty(data); \
        entry.tag_offset[tag] = offset;               \
        offset += entry.tag_length[tag]

    struct mp3entry id3;
    struct temp_file_entry entry;
    bool ret;
    int idx_id = -1;
    char tracknumfix[3];
    int offset = 0;
    int path_length = strlen(path);
    bool has_artist;

    DB_LOG("file", path);

    if (cachefd < 0 && !scan_outside)
        return ;

    /* Check for overlength file path. */
    if (path_length > MAX_PATH || path_length > TAG_MAXLEN)
    {
        /* Path can't be shortened. */
        logf("Too long path: %s", path);
        DB_LOG("error", "path too long");
        return ;
    }

    /* Check if the file is supported. */
    int afmt = probe_file_format(path);
    if (afmt == AFMT_UNKNOWN)
        return;
    scan_bar_step();
#ifndef __PCTOOL__
    check_bar_step(1);
#endif

#ifndef __PCTOOL__
    /* by which each table below finds it */
    const uint64_t hash = itunesdb_path_hash(path);
#endif

    /* Check if the file is already cached: by its name's hash in memory,
       else by the scan's table (find_known_file()). Not by the dircache's
       way, which reads through every entry for a file the database hasn't. */
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE) && !defined(__PCTOOL__)
    if (build_names_in_ram)
        idx_id = find_entry_ram_hash(path, &hash);
#endif

    /* Be sure the entry doesn't exist. */
    uint32_t known_mtime = 0;
    bool timed = false;
#ifndef __PCTOOL__
    if (idx_id < 0)
        idx_id = find_known_file(path, hash, &known_mtime, &timed);
    int masterfd = build_masterfd;
#else
    if (filenametag_fd >= 0 && idx_id < 0)
        idx_id = find_entry_disk(path, false);
    int masterfd = -1;
#endif

    /* Check if file has been modified. */
#ifndef __PCTOOL__
    /* the entry it had, on the disk and with its newest statistics, which
       the new one takes over (carry_numbers()) */
    struct index_entry known_disk, known_numbers;
#endif
    if (idx_id >= 0)
    {
        struct index_entry idx;

        /* TODO: Mark that the index exists (for fast reverse scan) */
        //found_idx[idx_id/8] |= idx_id%8;

        if (!timed)
        {
            if (!get_index(masterfd, idx_id, &idx, true))
            {
                logf("failed to retrieve index entry");
                DB_LOG("error", "failed to retrieve index entry");
                check_failed();
#ifdef HAVE_SYNCED_MENU_COVERS
                synced_failed_at(path, false);
#endif
                return ;
            }
            known_mtime = idx.tag_seek[tag_mtime];
        }

        if ((unsigned long)known_mtime == mtime)
        {
            /* No changes to file. */
#ifndef __PCTOOL__
            /* but to its tags in iTunesDB, as another program than Finder
               makes, which a stock iPod shows: added again with them if
               the database's differ */
            const int retag = itunesdb_has_record(hash) ?
                retag_differs(idx_id, masterfd, hash, &id3) : RETAG_SAME;
            if (retag != RETAG_TAGS)
#endif
            {
#ifndef __PCTOOL__
                /* the mark alone in its entry; not written, the song
                   compared again by a later import, as one whose tags the
                   database's aren't known to be */
                if (retag == RETAG_MARK
                    && !index_flag_set(idx_id, FLAG_EXPLICIT,
                                       id3.advisory == ID3_ADVISORY_EXPLICIT))
                    itunesdb_tags_forget(path);
                compilation_read(idx_id, path, afmt, &id3, size, mtime,
                                 masterfd);
#endif
                return ;
            }
            logf("Re-tagging: %s", path);
            DB_LOG("info", "re-tagging");
        }
        else
        {
            /* Metadata might have been changed. */
            logf("Re-adding: %s", path);
            DB_LOG("info", "re-adding");
        }
#ifndef __PCTOOL__
        /* the old entry goes as the commit takes the new one
           (replaced_note()), its statistics with the new one */
        if (!get_index(masterfd, idx_id, &known_disk, false)
            || !get_index(masterfd, idx_id, &known_numbers, true))
        {
            logf("failed to retrieve index entry");
            DB_LOG("error", "failed to retrieve index entry");
            check_failed();
#ifdef HAVE_SYNCED_MENU_COVERS
            synced_failed_at(path, false);
#endif
            return ;
        }
#else
        /* Delete the entry. */
        if (!delete_entry(idx_id))
        {
            logf("delete_entry failed: %d", idx_id);
            DB_LOG("error", "delete entry failed");
            return ;
        }
#endif
    }

#ifndef __PCTOOL__
    /* the check outside Finder's folder steps its bar by the songs whose tags
       it reads: new, or changed */
    check_bar_read();
#endif

    /*memset(&id3, 0, sizeof(struct mp3entry)); -- get_metadata does this for us */
    memset(&entry, 0, sizeof(struct temp_file_entry));
    memset(&tracknumfix, 0, sizeof(tracknumfix));
    int metadata_flags = METADATA_EXCLUDE_ID3_PATH;
#ifdef TAGCACHE_SORT_FIELDS
    /* the Sort fields of Finder's songs are iTunesDB's: those of the others
       are their tags' */
    const bool sort_fields = !itunesdb_synced_path(path);
    if (sort_fields)
        metadata_flags |= METADATA_SORT_FIELDS;
#endif
#ifndef __PCTOOL__
    /* and their copyrights, which Finder's songs have from iTunesDB */
    const bool outside = !itunesdb_synced_path(path);
    if (outside)
        metadata_flags |= METADATA_COPYRIGHT;
#endif
    long date = 0, added = 0;
    bool finder = false;
#ifndef __PCTOOL__
    /* what iTunesDB says of a file Finder added, as a stock iPod has it */
    struct tagcache_runtime itdb_rt = { 0 };
    ret = itunesdb_get_metadata(hash, &id3, &itdb_rt, &date, &added);
    finder = ret;
    /* In Finder's folder but not in iTunesDB, which the import just read
       whole: left there from an older sync, as a stock iPod leaves it
       unlisted. Added, the import's counts removed it again (update_entry()),
       and the next sync's scan added it anew, an entry more each time. */
    if (!ret && !outside && itunesdb_not_listed(hash))
    {
        DB_LOG("info", "not in iTunesDB");
        return;
    }
    if (!ret)
    {
#ifdef TAGCACHE_READ_WATCH
        if (unreadable_as_before(path, hash, size, mtime))
            return;
#endif
        if (!scan_guard_begin(hash, afmt, size, mtime))
        {
#ifdef TAGCACHE_READ_WATCH
            damaged_note(DAMAGED_FROZE, size, path);
#endif
            return;
        }
#ifdef TAGCACHE_READ_WATCH
        ret = read_song_tags(&id3, path, afmt, metadata_flags, size, mtime);
#else
        ret = get_metadata_afmt(&id3, -1, path, afmt, metadata_flags);
        if (!ret)
            check_failed(); /* none can tell what failed */
#endif
        scan_guard_end();
    }
#else
    (void)size;
    ret = get_metadata_afmt(&id3, -1, path, afmt, metadata_flags);
#endif

    if (!ret)
    {
        logf("get_metadata failed: %s", path);
        DB_LOG("error", "get_metadata failed");
        return ;
    }

    logf("-> %s", path);
#if !defined(__PCTOOL__) && defined(ITUNESDB_HAVE_ART)
    /* where its picture is, for the covers made after the scan, which then
       needn't read its tags again: of the imports Updating Library shows,
       whose end lets them go */
    if (!finder && import_phase != TAGCACHE_IMPORT_NONE)
        itunesdb_scan_song(path, mtime, &id3);
#endif

    if (id3.tracknum < 0)              /* Track number missing? */
    {
        id3.tracknum = -1;
    }

    if (id3.compilation)
        entry.flag |= FLAG_COMPILATION;
    if (id3.advisory == ID3_ADVISORY_EXPLICIT)
        entry.flag |= FLAG_EXPLICIT;
#ifndef __PCTOOL__
    /* the copyright of a song whose tags were read, as its file is now */
    if (!finder && outside)
        album_copyright_scan_song(hash, mtime, id3.copyright);
#endif

    /* Numeric tags */
    long year = id3.year;
    if (!finder)
        tagcache_song_date(&year, &date, id3.year_string);
    entry.tag_offset[tag_year] = year;
    entry.tag_offset[tag_date] = date;
    entry.tag_offset[tag_dateadded] = added;
    entry.tag_offset[tag_discnumber] = id3.discnum;
    entry.tag_offset[tag_tracknumber] = id3.tracknum;
    entry.tag_offset[tag_length] = id3.length;
    entry.tag_offset[tag_bitrate] = id3.bitrate;
    entry.tag_offset[tag_mtime] = mtime;
#ifndef __PCTOOL__
    /* and its counts, which the import would otherwise write to each new
       entry on the disk after the commit */
    entry.tag_offset[tag_playcount] = itdb_rt.playcount;
    entry.tag_offset[tag_rating] = itdb_rt.rating;
    if (itdb_rt.playcount || itdb_rt.rating)
        entry.flag |= FLAG_DIRTYNUM;
    restore_apply(hash, &entry);
    /* never the record's counts for a song the database has: its own, with
       the plays and the rating the computer hasn't had yet. Only if it's the
       same song: by iTunesDB's dbid for a Finder song the last sync had
       there, else, as before, if it's as long (build_numeric_indices()'s
       rule for the same path); another song there starts as new */
    if (idx_id >= 0)
    {
        const int same = itunesdb_synced_path(path) ? itunesdb_same_song(hash)
                                                    : -1;
        if (same > 0
            || (same < 0 && known_numbers.tag_seek[tag_length]
                            == entry.tag_offset[tag_length]))
            carry_numbers(&entry, &known_numbers);
    }
#endif

    /* String tags. */
    has_artist = id3.artist != NULL
        && strlen(id3.artist) > 0;
    /* an album without an album artist is its track's artist's, as on a stock
       iPod: Cover Flow tells albums apart by name and album artist */
    const bool albumartist_is_artist = has_artist
        && (id3.albumartist == NULL || !strlen(id3.albumartist));
    if (id3.albumartist && id3.albumartist[0])
        entry.flag |= FLAG_ALBUMARTIST;
    if (albumartist_is_artist)
        id3.albumartist = id3.artist;

    ADD_TAG(entry, tag_filename, &path);
    ADD_TAG(entry, tag_title, &id3.title);
    ADD_TAG(entry, tag_artist, &id3.artist);
    ADD_TAG(entry, tag_album, &id3.album);
    ADD_TAG(entry, tag_genre, &id3.genre_string);
    ADD_TAG(entry, tag_composer, &id3.composer);
    ADD_TAG(entry, tag_comment, &id3.comment);
    ADD_TAG(entry, tag_albumartist, &id3.albumartist);
    if (has_artist)
    {
        ADD_TAG(entry, tag_virt_canonicalartist, &id3.artist);
    }
    else
    {
        ADD_TAG(entry, tag_virt_canonicalartist, &id3.albumartist);
    }
    ADD_TAG(entry, tag_grouping, &id3.grouping);
    entry.data_length = offset;

    /* the check outside Finder's folder makes the file with its first */
    if (cachefd < 0 && !open_scan_temp())
        return;
#ifndef __PCTOOL__
    if (idx_id >= 0 && !replaced_note(idx_id, &known_disk))
        return;
    /* a Finder song's tags are iTunesDB's, as on a stock iPod: those of its
       file, which changed, until an import compares them */
    if (idx_id >= 0 && !finder && itunesdb_synced_path(path))
        itunesdb_tags_forget(path);
#endif
#ifdef TAGCACHE_SORT_FIELDS
    if (sort_fields)
        sort_scan_song(&id3, has_artist, albumartist_is_artist);
#endif

    /* Write the header */
    scan_put(&entry, sizeof(struct temp_file_entry));

    /* And tags also... Correct order is critical */
    write_item(path);
    write_item(id3.title);
    write_item(id3.artist);
    write_item(id3.album);
    write_item(id3.genre_string);
    write_item(id3.composer);
    write_item(id3.comment);
    write_item(id3.albumartist);
    if (has_artist)
    {
        write_item(id3.artist);
    }
    else
    {
        write_item(id3.albumartist);
    }
    write_item(id3.grouping);

    total_entry_count++;

    #undef ADD_TAG
}
#endif /*!defined(PLUGIN)*/


/* the crc of a name in lower case, in one call rather than one for each
   character: by which the commit finds a name again, and its Sort field */
static unsigned name_crc(const char *str)
{
    static char lower[TAG_MAXLEN + 1];
    int i;
    for (i = 0; str[i] != '\0' && i < TAG_MAXLEN; i++)
        lower[i] = tolower(str[i]);
    return crc_32(lower, i, 0xffffffff);
}

#ifdef TAGCACHE_SORT_FIELDS
/* The Sort fields, the names that names sort by as Music has them, while a
   commit loads them: from the files of Finder's, of the files' tags kept and
   of those the scan just found, in this order of precedence. At the end of
   the commit's buffer, below the master file, sorted to be looked up by tag
   and crc. */
enum { SORT_FROM_FINDER, SORT_FROM_SCAN, SORT_FROM_FILES };
struct sort_pair {
    uint32_t crc;       /* of the name, name_crc()'s */
    const char *name;
    const char *value;
    uint8_t tag;
    uint8_t from;
    bool used;          /* its name is still one of its tag's */
};
static struct sort_pair *sort_pairs;
static long sort_pair_count;
static size_t sort_values_size;  /* of their Sort fields, for the buffer */
static uint32_t sort_finder_crc; /* of Finder's file, the commit's order mark's */
static bool sort_files_kept;     /* those of files' tags were read */
static int sort_build_tag = -1;  /* the tag build_index() puts in, or -1 */

/* the value of the name for the tag the commit builds, NULL for none */
static const char *sort_value(unsigned crc, const char *name)
{
    long lo = 0, hi = sort_pair_count;
    while (lo < hi)
    {
        const long mid = (lo + hi) / 2;
        const struct sort_pair *p = &sort_pairs[mid];
        if (p->tag < sort_build_tag || (p->tag == sort_build_tag && p->crc < crc))
            lo = mid + 1;
        else
            hi = mid;
    }
    const char *value = NULL;
    for (; lo < sort_pair_count && sort_pairs[lo].tag == sort_build_tag
           && sort_pairs[lo].crc == crc; lo++)
    {
        if (strcasecmp(sort_pairs[lo].name, name))
            continue;
        sort_pairs[lo].used = true;
        if (!value)
            value = sort_pairs[lo].value;
    }
    return value;
}

/* the place of a tag among those of Quick Scroll's letters, -1 for one of
   no list's */
static int initial_slot(int tag)
{
    for (size_t i = 0; i < INITIAL_TAGS; i++)
    {
        if (initial_tags[i] == tag)
            return i;
    }
    return -1;
}

/* The commit writes a name of the tag of that slot at seek, its letter that,
   0 for none: noted if it's another than the one before. In the last room
   left, that the letters from there on aren't known. */
static void initial_note(int slot, int32_t seek, ucschar_t letter)
{
    const int n = initials.count[slot];
    if (letter > 0xffff)
        letter = 0; /* beyond what's noted */
    if (n == INITIALS_PER_TAG || (n > 0 && initials.letter[slot][n - 1] == letter))
        return;
    initials.seek[slot][n] = seek;
    initials.letter[slot][n] = n == INITIALS_PER_TAG - 1 ? 0 : letter;
    initials.count[slot] = n + 1;
}
#endif /* TAGCACHE_SORT_FIELDS */

static bool tempbuf_insert(char *str, int id, int idx_id, bool unique)
{
    struct tempbuf_searchidx *index = (struct tempbuf_searchidx *)tempbuf;
    int len = strlen(str)+1;
    int i;
    unsigned *crcbuf = (unsigned *)&tempbuf[tempbuf_size-4];
    const unsigned crc32 = name_crc(str);

    if (unique)
    {
        /* Check if the crc does not exist -> entry does not exist for sure. */
        for (i = crc_heads[crc32 & crc_mask]; i >= 0; i = crc_next[i])
        {
            if (crcbuf[-i] != crc32)
                continue;

            if (!strcasecmp(str, index[i].str))
            {
                if (id < 0 || id >= lookup_buffer_depth)
                {
                    logf("lookup buf overf.: %d", id);
                    return false;
                }

                lookup[id] = &index[i];
                return true;
            }
        }
    }

    /* Insert to CRC buffer. */
    crcbuf[-tempbufidx] = crc32;
    tempbuf_left -= 4;

    /* Insert it to the buffer. */
    tempbuf_left -= len;
    if (tempbuf_left - 4 < 0 || tempbufidx >= commit_entry_count)
    {
        logf("temp buf error rem: %ld idx: %ld / %ld",
             tempbuf_left, tempbufidx, commit_entry_count-1);
        return false;
    }
    if (id >= lookup_buffer_depth)
    {
        logf("lookup buf overf. #2: %d", id);
        return false;
    }

    if (id >= 0)
    {
        lookup[id] = &index[tempbufidx];
        index[tempbufidx].idlist.id = id;
    }
    else
        index[tempbufidx].idlist.id = -1;

    index[tempbufidx].idlist.next = NULL;
    index[tempbufidx].idx_id = idx_id;
    index[tempbufidx].seek = -1;
    index[tempbufidx].str = &tempbuf[tempbuf_pos];
    memcpy(index[tempbufidx].str, str, len);
    tempbuf_pos += len;

    /* what it sorts by: its Sort field, copied after it, as Music takes
       one, with its article; or itself without its own, or with Use Sort
       Fields Off. The pair is looked up then too, as one still used, for
       the database's next file of them (write_sort_files()) */
    const char *key;
    if (!strcmp(str, UNTAGGED))
    {
        key = index[tempbufidx].str;
        index[tempbufidx].group = GROUP_UNTAGGED;
    }
    else
    {
        bool article = true;
        key = index[tempbufidx].str;
#ifdef TAGCACHE_SORT_FIELDS
        const char *value = sort_build_tag >= 0 ? sort_value(crc32, str) : NULL;
        if (!commit_sort_fields)
            value = NULL;
        const int value_len = value ? (int)strlen(value) + 1 : 0;
        if (value && tempbuf_left - value_len - 4 >= 0)
        {
            key = memcpy(&tempbuf[tempbuf_pos], value, value_len);
            tempbuf_pos += value_len;
            tempbuf_left -= value_len;
            article = false;
        }
#endif
        key = sortkey_start(key, article);
        index[tempbufidx].group = 1 + sortkey_group_with(key, commit_first);
    }
    index[tempbufidx].key = key - index[tempbufidx].str;
    crc_next[tempbufidx] = crc_heads[crc32 & crc_mask];
    crc_heads[crc32 & crc_mask] = tempbufidx;
    tempbufidx++;

    return true;
}

/* by the rules of sortkey.c, <Untagged> first */
static int compare(const void *p1, const void *p2)
{
    do_timed_yield();

    const struct tempbuf_searchidx *e1 = p1, *e2 = p2;
    if (e1->group != e2->group)
        return e1->group < e2->group ? -1 : 1;
    if (e1->group == GROUP_UNTAGGED)
        return 0;
    const int d = sortkey_compare_from_with(e1->str + e1->key,
                                            e2->str + e2->key, commit_first);
    return d ? d : strcmp(e1->str, e2->str);
}

/* The old entries, the first old_n, came in sorted from the old tag file:
   the new ones are sorted alone and merged in. Sorting all again was the
   largest part of a commit. False when the old ones aren't sorted. */
static bool merge_sorted(struct tempbuf_searchidx *index, long old_n)
{
    long new_n = tempbufidx - old_n;
    if (old_n == 0)
        return false;
    for (long i = 1; i < old_n; i++)
    {
        if (compare(&index[i - 1], &index[i]) > 0)
            return false;
    }
    if (new_n <= 0)
        return true;

    long pos = tempbuf_pos, left = tempbuf_left;
    ALIGN_BUFFER(pos, left, alignof(struct tempbuf_searchidx));
    if (left < (long)(new_n * sizeof(*index)))
        return false;
    struct tempbuf_searchidx *added = (struct tempbuf_searchidx *)&tempbuf[pos];

    qsort(&index[old_n], new_n, sizeof(*index), compare);
    memcpy(added, &index[old_n], new_n * sizeof(*index));
    /* from the end, an old one before a new one it equals */
    long i = old_n - 1, j = new_n - 1, k = tempbufidx - 1;
    while (j >= 0)
    {
        if (i >= 0 && compare(&index[i], &added[j]) > 0)
            index[k--] = index[i--];
        else
            index[k--] = added[j--];
    }
    return true;
}

static int tempbuf_sort(int fd, long old_n)
{
    struct tempbuf_searchidx *index = (struct tempbuf_searchidx *)tempbuf;
    struct tagfile_entry fe;
    int i;
    int length;

    /* Generate reverse lookup entries. */
    for (i = 0; i < lookup_buffer_depth; i++)
    {
        struct tempbuf_id_list *idlist;

        if (!lookup[i])
            continue;

        if (lookup[i]->idlist.id == i)
            continue;

        ALIGN_BUFFER(tempbuf_pos, tempbuf_left, alignof(struct tempbuf_id_list));
        tempbuf_left -= sizeof(struct tempbuf_id_list);
        if (tempbuf_left < 0)
            return -1;

        /* after the head: the order doesn't matter, and walking to the end
           was quadratic */
        struct tempbuf_id_list *head = &lookup[i]->idlist;
        idlist = (struct tempbuf_id_list *)&tempbuf[tempbuf_pos];
        tempbuf_pos += sizeof(struct tempbuf_id_list);
        idlist->id = i;
        idlist->next = head->next;
        head->next = idlist;

        do_timed_yield();
    }

    if (!merge_sorted(index, old_n))
        qsort(index, tempbufidx, sizeof(struct tempbuf_searchidx), compare);
    memset(lookup, 0, lookup_buffer_depth * sizeof(struct tempbuf_searchidx **));

#ifdef TAGCACHE_SORT_FIELDS
    const int initials_of = initial_slot(sort_build_tag);
    if (initials_of >= 0)
        initials.count[initials_of] = 0;
    /* Han first, as for Chinese and Japanese: each ideograph a letter of its
       own, which took all the room from the alphabets after them. 40 of them,
       about what an English menu left Han in a mixed library, then none for
       the rest, so the alphabets after them keep their letters */
    const bool han_first = commit_first & SORTKEY_FIRST(SORTKEY_ALPHABET_HAN);
    int han_letters = 0;
    ucschar_t han_last = 0;
#endif
    off_t pos = lseek(fd, 0, SEEK_CUR);
    tagfile_wbuf_used = 0;
    for (i = 0; i < tempbufidx; i++)
    {
        struct tempbuf_id_list *idlist = &index[i].idlist;

        /* Fix the lookup list. */
        while (idlist != NULL)
        {
            if (idlist->id >= 0)
                lookup[idlist->id] = &index[i];
            idlist = idlist->next;
        }

        index[i].seek = pos;
#ifdef TAGCACHE_SORT_FIELDS
        if (initials_of >= 0)
        {
            ucschar_t letter = index[i].group == GROUP_UNTAGGED ? 0
                               : sortkey_initial(index[i].str + index[i].key);
            if (han_first && sortkey_alphabet_of(letter) == SORTKEY_ALPHABET_HAN)
            {
                if (letter != han_last)
                    han_letters++;
                han_last = letter;
                if (han_letters > INITIALS_HAN_FIRST)
                    letter = 0;
            }
            initial_note(initials_of, pos, letter);
        }
#endif
        length = strlen(index[i].str) + 1;
        fe.tag_length = length;
        fe.idx_id = index[i].idx_id;

        /* Check the chunk alignment. */
        if ((fe.tag_length + sizeof(struct tagfile_entry))
            % TAGFILE_ENTRY_CHUNK_LENGTH)
        {
            fe.tag_length += TAGFILE_ENTRY_CHUNK_LENGTH -
                ((fe.tag_length + sizeof(struct tagfile_entry))
                 % TAGFILE_ENTRY_CHUNK_LENGTH);
        }
        pos += sizeof(struct tagfile_entry) + fe.tag_length;

        struct tagfile_entry e = fe;
        swap_tagfile_entry(&e);
        if (!tagfile_wbuf_put(fd, &e, sizeof(e)))
        {
            logf("tempbuf_sort: write error #1");
            return -1;
        }

        if (!tagfile_wbuf_put(fd, index[i].str, length))
        {
            logf("tempbuf_sort: write error #2");
            return -2;
        }

        /* Write some padding. */
        if (fe.tag_length - length > 0)
            tagfile_wbuf_put(fd, "XXXXXXXX", fe.tag_length - length);

        do_timed_yield();
    }

    if (!tagfile_wbuf_flush(fd))
    {
        logf("tempbuf_sort: write error #3");
        return -3;
    }

    return i;
}

inline static struct tempbuf_searchidx* tempbuf_locate(int id)
{
    if (id < 0 || id >= lookup_buffer_depth)
        return NULL;

    return lookup[id];
}


inline static int tempbuf_find_location(int id)
{
    struct tempbuf_searchidx *entry;

    entry = tempbuf_locate(id);
    if (entry == NULL)
        return -1;

    return entry->seek;
}

/* Files read in order go through this, a block at a time: a read() for
   each part of each entry cost the iPod about as much for a few bytes as
   for a few KB. The temporary file of a commit took 2 s for 1200 new songs,
   loading the database into memory 1.7 s for 5700 songs. */
struct bufread {
    int fd;
    off_t pos;  /* of buf[0] in the file */
    int len;    /* bytes in buf */
    off_t at;   /* where the next read starts */
    char *buf;
    int size;
};

static char tmpr_buf[16384] STORAGE_ALIGN_ATTR;
static char tagr_buf[16384] STORAGE_ALIGN_ATTR;
static struct bufread tmpr; /* the temporary file in a commit */
static struct bufread tagr; /* a tag file */

static void br_start(struct bufread *br, int fd, off_t at, char *buf,
                     int size)
{
    br->fd = fd;
    br->pos = br->len = 0;
    br->at = at;
    br->buf = buf;
    br->size = size;
}

static ssize_t br_read(struct bufread *br, void *data, size_t len)
{
    size_t done = 0;
    while (done < len)
    {
        if (br->at < br->pos || br->at >= br->pos + br->len)
        {
            br->pos = br->at & ~(off_t)2047;
            br->len = 0;
            if (lseek(br->fd, br->pos, SEEK_SET) != br->pos)
                break;
            ssize_t n = read(br->fd, br->buf, br->size);
            if (n <= br->at - br->pos)
                break;
            br->len = n;
        }
        size_t n = MIN(len - done, (size_t)(br->pos + br->len - br->at));
        memcpy((char *)data + done, br->buf + (br->at - br->pos), n);
        done += n;
        br->at += n;
    }
    return done;
}

static void tmpr_start(int fd, off_t at)
{
    br_start(&tmpr, fd, at, tmpr_buf, sizeof(tmpr_buf));
}

static ssize_t tmpr_read(void *data, size_t len)
{
    return br_read(&tmpr, data, len);
}

/* tag files from where open_tag_fd() left them */
static void tagr_start(int fd)
{
    br_start(&tagr, fd, sizeof(struct tagcache_header), tagr_buf,
             sizeof(tagr_buf));
}

static ssize_t tagr_read_entry(struct tagfile_entry *tfe)
{
    ssize_t ret = br_read(&tagr, tfe, sizeof(*tfe));
    if (ret == sizeof(*tfe) && tc_stat.econ)
        swap_tagfile_entry(tfe);
    return ret;
}

/* as read_tagfile_entry_and_tag() */
static enum e_read_errors tagr_read_entry_and_tag(struct tagfile_entry *tfe,
                                                  char *buf, int bufsz)
{
    if (tagr_read_entry(tfe) != sizeof(struct tagfile_entry))
        return e_ENTRY_SIZEMISMATCH;

    long tag_length = tfe->tag_length;
    if ((unsigned long)tag_length >= (unsigned long)bufsz)
        return e_TAG_TOOLONG;

    if (tag_length > 0 && br_read(&tagr, buf, tag_length) != tag_length)
        return e_TAG_SIZEMISMATCH;

    str_setlen(buf, tag_length);
    return (tag_length > 0 && *buf) ? e_SUCCESS : e_SUCCESS_LEN_ZERO;
}

#ifdef TAGCACHE_COMPACT
/* The commit's map from the old entries' numbers to the new ones, in the
   buffer below the master file (compact_carve()): a bit for each old entry
   left out, and for each word of bits the entries left out before it. None
   (bits NULL) where the commit keeps every entry. */
struct compact_map
{
    uint32_t *bits, *before;
    long old;     /* the old entries */
    long dropped; /* those left out */
    /* from before the master's swap to the remap of the queue, which isn't
       written meanwhile: its numbers may be the old master's, and the
       master the new one. With command_queue_mutex. */
    bool queue_held;
};
static struct compact_map compact;
/* the commit id of the master a commit kept the deleted entries in, its
   names' file not as compact_names() requires: no commit for them alone
   (compact_if_due(), compact_boot_due()) until another commit, -1 for
   none; kept in the dead mark for the boot */
static int32_t compact_refused = -1;

/* dead_entries kept for the boot, with the master's commit id and entries
   it is of: written as it differs from the last */
static void dead_mark_write(int32_t commitid, int32_t entries)
{
    const struct dead_mark now = { TAGCACHE_MAGIC, commitid, entries,
                                   dead_entries, compact_refused == commitid };
    if (dead_entries < 0 || !memcmp(&now, &dead_written, sizeof(now)))
        return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s/" TAGCACHE_FILE_DEAD, tc_stat.db_path);
    /* the boot counts them from the master without it */
    struct fw w;
    fw_open(&w, path, FW_OPTIONAL, NULL, 0);
    fw_put(&w, &now, sizeof(now));
    if (fw_close(&w, true))
        dead_written = now;
}

static size_t compact_room(long count)
{
    return 2 * ((count + 31) / 32) * sizeof(uint32_t) + 8;
}

/* the map's room, below the end of the buffer as it is now */
static void compact_carve(long count, bool drop)
{
    const long words = (count + 31) / 32;
    uint32_t *room = (uint32_t *)ALIGN_DOWN(tempbuf + tempbuf_size
        - 2 * words * sizeof(uint32_t), 4);
    tempbuf_size = ((char *)room - tempbuf) & ~0x03;
    compact.bits = drop && words > 0 ? room : NULL;
    compact.before = room + words;
    compact.old = count;
    compact.dropped = 0;
}

/* the deleted entries of commit_idx into the map, once it's loaded */
static void compact_plan(void)
{
    if (!compact.bits)
        return;
    long dropped = 0;
    for (long w = 0; w * 32 < compact.old; w++)
    {
        uint32_t bits = 0;
        for (long i = w * 32; i < MIN(compact.old, w * 32 + 32); i++)
        {
            if (commit_idx[i].flag & FLAG_DELETED)
                bits |= 1u << (i & 31);
        }
        compact.before[w] = dropped;
        compact.bits[w] = bits;
        dropped += __builtin_popcount(bits);
    }
    compact.dropped = dropped;
}

/* an old entry's new number, -1 for one left out; commit_idx's places after
   the old entries are the new ones' */
static long compact_index(long idx)
{
    if (!compact.dropped || idx < 0)
        return idx;
    if (idx >= compact.old)
        return idx - compact.dropped;
    const uint32_t word = compact.bits[idx >> 5], bit = 1u << (idx & 31);
    if (word & bit)
        return -1;
    return idx - compact.before[idx >> 5]
           - __builtin_popcount(word & (bit - 1));
}
#endif /* TAGCACHE_COMPACT */

/* the clock's time, in the scale of the times of plays, or 0 if it's before
   this firmware was built, as after the battery ran flat */
static long clock_time(void)
{
#if CONFIG_RTC && !defined(PLUGIN) && !defined(__PCTOOL__)
    struct tm *tm = get_time();
    if (valid_time(tm) && tm->tm_year + 1900 >= YEAR)
        return mktime(tm);
#endif
    return 0;
}

#define DATEADDED_MIN 978307200 /* 2001-01-01 */
/* The import goes on with the first build of the database, which a reset or
   USB cut short: the scan's file it left began the database
   (update_and_reload()). Its new songs are of that build, as without the
   cut, not new to a database there was: no commit id, the file's time. */
static bool commit_first_build;

/* The date added of a song the commit adds without one: the commit's time,
   now, if it's new to a database there was, so a copy's songs have one time;
   else its file's time, from 2001 to now; else 0 */
static long date_added(long mtime, bool new_song, long now)
{
    if (new_song && now)
        return now;
    if (mtime >= DATEADDED_MIN && (!now || mtime <= now))
        return mtime;
    return 0;
}

/* A deleted entry's statistics, for a new entry that matches it: the last of
   its matches in the database's order gives the counts */
static void resurrect_take(struct temp_file_entry *tfe,
                           const struct index_entry *idx)
{
    static const unsigned char tags[] = {
        tag_playcount, tag_rating, tag_playtime, tag_lastplayed, tag_commitid,
        tag_lastelapsed, tag_lastoffset
    };
    for (unsigned k = 0; k < ARRAYLEN(tags); k++)
        tfe->tag_offset[tags[k]] = idx->tag_seek[tags[k]];
    /* its tags changed, it keeps the date it was added */
    if (!tfe->tag_offset[tag_dateadded])
        tfe->tag_offset[tag_dateadded] = idx->tag_seek[tag_dateadded];
    logf("Entry resurrected");
}

/* Without room for the lists of resurrect_batch(): every deleted entry not
   resurrected yet against every new entry of the batch, yielding as it goes.
   Its time grows with the product of the two counts: thousands of each held
   the CPU past the hang catcher's 10 s without the yield. A safeguard only:
   commit()'s room check for the tags' indices leaves several times the
   lists' size. */
static void resurrect_compare_all(struct temp_file_entry *entrybuf, int count,
                                  long old_count)
{
    for (long i = 0; i < old_count && !USR_CANCEL; i++)
    {
        struct index_entry *idx = &commit_idx[i];

        /**
         * Skip unless the entry is marked as being deleted
         * or the data has already been resurrected.
         */
        if (!(idx->flag & FLAG_DELETED) || (idx->flag & FLAG_RESURRECTED))
            continue;

        /* Now try to match the entry. */
        /**
         * To succesfully match a song, the following conditions
         * must apply:
         *
         * For numeric fields: tag_length
         * - Full identical match is required
         *
         * If tag_filename matches, no further checking necessary.
         *
         * For string hashes: tag_artist, tag_album, tag_title
         * - All three of these must match
         */
        for (int j = 0; j < count; j++)
        {
            struct temp_file_entry *tfe = &entrybuf[j];

            if (!(j & 255))
                do_timed_yield();

            /* one with its own entry's statistics, or the old
               database's, keeps them */
            if (tfe->flag & FLAG_RESTORED)
                continue;

            /* Try to match numeric fields first. */
            if (tfe->tag_offset[tag_length] != idx->tag_seek[tag_length])
                continue;

            /* Now it's time to do the hash matching. */
            if (tfe->tag_offset[tag_filename] != idx->tag_seek[tag_filename])
            {
                int match_count = 0;

                /* No filename match, check if we can match two other tags. */
#define tmpdb_match(tag) \
    if (tfe->tag_offset[tag] == idx->tag_seek[tag]) \
        match_count++

                tmpdb_match(tag_artist);
                tmpdb_match(tag_album);
                tmpdb_match(tag_title);

                if (match_count < 3)
                {
                    /* Still no match found, give up. */
                    continue;
                }
            }

            resurrect_take(tfe, idx);

            /* Avoid processing this entry again. */
            idx->flag |= FLAG_RESURRECTED;
        }
    }
}

/* The deleted entries not resurrected yet, by their indices in commit_idx,
   in two lists of n each: by length, title and index, then by length, file
   name and index. A new entry looks up the deleted ones that match it, by
   the same length and file name or the same length, artist, album and title,
   instead of being compared with each. RESURRECT_MATCHED marks an index a
   new entry of the batch took from. */
#define RESURRECT_MATCHED 0x80000000u
static int resurrect_tag; /* the list's string, for the sort */

static int resurrect_cmp(const void *a, const void *b)
{
    const uint32_t ia = *(const uint32_t *)a, ib = *(const uint32_t *)b;
    const int32_t *sa = commit_idx[ia].tag_seek, *sb = commit_idx[ib].tag_seek;
    if (sa[tag_length] != sb[tag_length])
        return sa[tag_length] < sb[tag_length] ? -1 : 1;
    if (sa[resurrect_tag] != sb[resurrect_tag])
        return sa[resurrect_tag] < sb[resurrect_tag] ? -1 : 1;
    return ia < ib ? -1 : ia > ib;
}

/* where the run of that length and string begins in a list of n */
static long resurrect_find(const uint32_t *list, long n, int tag,
                           int32_t length, int32_t hash)
{
    long lo = 0, hi = n;
    while (lo < hi)
    {
        const long mid = lo + (hi - lo) / 2;
        const int32_t *s =
            commit_idx[list[mid] & ~RESURRECT_MATCHED].tag_seek;
        if (s[tag_length] < length
            || (s[tag_length] == length && s[tag] < hash))
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* the index at list[at] while the run goes on, else UINT32_MAX */
static uint32_t resurrect_at(const uint32_t *list, long n, long at, int tag,
                             int32_t length, int32_t hash)
{
    if (at >= n)
        return UINT32_MAX;
    const uint32_t i = list[at] & ~RESURRECT_MATCHED;
    const int32_t *s = commit_idx[i].tag_seek;
    return s[tag_length] == length && s[tag] == hash ? i : UINT32_MAX;
}

/* A batch's new entries, each taking from the deleted entries it matches in
   the database's order, as the comparison of every pair did. A deleted entry
   is resurrected after the batch, as that left the batch's other entries to
   take from it too, and none of the next batch's. */
static void resurrect_batch(struct temp_file_entry *entrybuf, int count,
                            uint32_t *lists, long n)
{
    uint32_t *by_title = lists, *by_name = lists + n;

    for (int j = 0; j < count && !USR_CANCEL; j++)
    {
        struct temp_file_entry *tfe = &entrybuf[j];

        if (!(j & 255))
            do_timed_yield();

        /* one with its own entry's statistics, or the old database's, keeps
           them */
        if (tfe->flag & FLAG_RESTORED)
            continue;

        const int32_t length = tfe->tag_offset[tag_length];
        const int32_t title = tfe->tag_offset[tag_title];
        const int32_t name = tfe->tag_offset[tag_filename];
        long t = resurrect_find(by_title, n, tag_title, length, title);
        long f = resurrect_find(by_name, n, tag_filename, length, name);
        /* the two runs merged by index, each index once */
        while (true)
        {
            const uint32_t at_title =
                resurrect_at(by_title, n, t, tag_title, length, title);
            const uint32_t at_name =
                resurrect_at(by_name, n, f, tag_filename, length, name);
            const uint32_t i = MIN(at_title, at_name);
            if (i == UINT32_MAX)
                break;

            const struct index_entry *idx = &commit_idx[i];
            const bool match = at_name == i
                || (idx->tag_seek[tag_artist] == tfe->tag_offset[tag_artist]
                    && idx->tag_seek[tag_album] == tfe->tag_offset[tag_album]);
            if (match && !(idx->flag & FLAG_RESURRECTED))
            {
                resurrect_take(tfe, idx);
                if (at_title == i)
                    by_title[t] |= RESURRECT_MATCHED;
                if (at_name == i)
                    by_name[f] |= RESURRECT_MATCHED;
            }
            if (at_title == i)
                t++;
            if (at_name == i)
                f++;
        }
    }

    for (long k = 0; k < 2 * n; k++)
    {
        if (lists[k] & RESURRECT_MATCHED)
        {
            lists[k] &= ~RESURRECT_MATCHED;
            commit_idx[lists[k]].flag |= FLAG_RESURRECTED;
        }
    }
}

#ifdef TAGCACHE_COMPACT
/* The names of the entries kept, from the old file into a new one in their
   new order, each entry's seek moved with its name: those left out stay
   behind. The new file's descriptor, after its last name, or -1. */
static int compact_names(int oldfd, const struct tagcache_header *old)
{
    const int fd = open_pathfmt(build_idx_buf, build_idx_bufsz,
                                O_WRONLY | O_CREAT | O_TRUNC,
                                "%s/" TAGCACHE_FILE_INDEX_NEW,
                                tc_stat.db_path, tag_filename);
    if (fd < 0)
        return -1;
    struct tagcache_header tch = { TAGCACHE_MAGIC, 0, 0 };
    bool ok = write_tagcache_header(fd, &tch) == sizeof(tch);
    off_t pos = sizeof(tch);
    long kept = 0;
    tagfile_wbuf_used = 0;
    tagr_start(oldfd);
    for (long i = 0; ok && i < old->entry_count && !USR_CANCEL; i++)
    {
        struct tagfile_entry e;
        const off_t loc = tagr.at;
        const enum e_read_errors rc =
            tagr_read_entry_and_tag(&e, build_idx_buf, build_idx_bufsz);
        if (rc == e_SUCCESS_LEN_ZERO)
            continue;
        if (rc != e_SUCCESS)
        {
            ok = false;
            break;
        }
        if (e.idx_id < 0 || e.idx_id >= compact.old)
            continue;
        struct index_entry *idx = &commit_idx[e.idx_id];
        if ((idx->flag & FLAG_DELETED) || idx->tag_seek[tag_filename] != loc)
            continue;
        struct tagfile_entry fe = { e.tag_length, compact_index(e.idx_id) };
        swap_tagfile_entry(&fe);
        ok = tagfile_wbuf_put(fd, &fe, sizeof(fe))
             && tagfile_wbuf_put(fd, build_idx_buf, e.tag_length);
        idx->tag_seek[tag_filename] = pos;
        pos += sizeof(fe) + e.tag_length;
        kept++;
        do_timed_yield();
    }
    ok = tagfile_wbuf_flush(fd) && ok;
    /* every entry kept has its name, as the load from the disk requires */
    if (!ok || kept != compact.old - compact.dropped)
    {
        health_note("library commit: the names of %ld entries of %ld kept"
                    " copied%s", kept, compact.old - compact.dropped,
                    ok ? "" : ", a read or write failed");
        close(fd);
        return -1;
    }
    tempbufidx = kept;
    return fd;
}

/* Whether compact_names() finds the name of every entry kept: read alone,
   before any tag's file is built with the new numbers */
static bool compact_names_whole(void)
{
    struct tagcache_header tch;
    const int fd = open_tag_fd(&tch, tag_filename, false);
    if (fd < 0)
        return true; /* none to copy: build_index() makes the file anew */
    bool ok = true;
    long kept = 0;
    tagr_start(fd);
    for (long i = 0; ok && i < tch.entry_count && !USR_CANCEL; i++)
    {
        struct tagfile_entry e;
        const off_t loc = tagr.at;
        const enum e_read_errors rc =
            tagr_read_entry_and_tag(&e, build_idx_buf, build_idx_bufsz);
        if (rc == e_SUCCESS_LEN_ZERO)
            continue;
        ok = rc == e_SUCCESS;
        if (!ok || e.idx_id < 0 || e.idx_id >= compact.old)
            continue;
        const struct index_entry *idx = &commit_idx[e.idx_id];
        if (!(idx->flag & FLAG_DELETED) && idx->tag_seek[tag_filename] == loc)
            kept++;
        do_timed_yield();
    }
    close(fd);
    return USR_CANCEL || (ok && kept == compact.old - compact.dropped);
}

/* The entries kept moved down in commit_idx in their order, the added ones
   after them */
static void compact_entries(long added)
{
    if (!compact.dropped)
        return;
    long kept = 0;
    for (long i = 0; i < compact.old; i++)
    {
        if (!(commit_idx[i].flag & FLAG_DELETED))
            commit_idx[kept++] = commit_idx[i];
    }
    memmove(&commit_idx[kept], &commit_idx[compact.old],
            added * sizeof(struct index_entry));
    commit_mh.tch.entry_count = kept;
}

/* Before the swap: the queue is held, for a write of it from another
   thread, as at USB, would put the old numbers into the new master */
static void compact_hold_queue(void)
{
    mutex_lock(&command_queue_mutex);
    compact.queue_held = compact.dropped > 0;
    mutex_unlock(&command_queue_mutex);
}

/* After the swap, the numbers queued go to the entries' new places, if the
   new master is the one in place (moved); one of an entry left out goes
   nowhere (get_index()). The playback's tracks take theirs at the same
   time, nothing yielding between: no other thread sees a track numbered
   otherwise than the queue. */
static void compact_after_swap(bool moved)
{
    mutex_lock(&command_queue_mutex);
    if (moved && compact.dropped)
    {
        for (int i = command_queue_ridx; i != command_queue_widx; )
        {
            struct tagcache_command_entry *ce = &command_queue[i];
            if (ce->command == CMD_UPDATE_NUMERIC)
                ce->idx_id = compact_index(ce->idx_id);
            if (++i >= TAGCACHE_COMMAND_QUEUE_LENGTH)
                i = 0;
        }
        audio_entries_renumber(compact_index);
        entries_numbering++;
    }
    compact.queue_held = false;
    mutex_unlock(&command_queue_mutex);
}
#endif /* TAGCACHE_COMPACT */

static bool build_numeric_indices(struct tagcache_header *h, int tmpfd)
{
    const long old_count = commit_mh.tch.entry_count;
    const long now = clock_time();
    struct temp_file_entry *entrybuf = (struct temp_file_entry *)tempbuf;
    int max_entries;
    int entries_processed = 0;
    int i, j;

    /* the deleted entries whose statistics new ones may take, in their lists
       at the end of the buffer, if they leave at least half of it to the new
       entries */
    long resurrect_count = 0;
    for (i = 0; i < old_count; i++)
    {
        if ((commit_idx[i].flag & (FLAG_DELETED | FLAG_RESURRECTED))
            == FLAG_DELETED)
            resurrect_count++;
    }
    const size_t lists_size = resurrect_count * 2 * sizeof(uint32_t);
    uint32_t *lists = NULL;
    char *entries_end = tempbuf + tempbuf_size;
    if (resurrect_count > 0 && lists_size <= tempbuf_size / 2)
    {
        lists = (uint32_t *)ALIGN_DOWN(entries_end - lists_size, 4);
        entries_end = (char *)lists;
        long k = 0;
        for (i = 0; i < old_count; i++)
        {
            if ((commit_idx[i].flag & (FLAG_DELETED | FLAG_RESURRECTED))
                == FLAG_DELETED)
            {
                lists[k] = lists[resurrect_count + k] = i;
                k++;
            }
        }
        resurrect_tag = tag_title;
        qsort_yielding(lists, resurrect_count, sizeof(*lists), resurrect_cmp);
        resurrect_tag = tag_filename;
        qsort_yielding(lists + resurrect_count, resurrect_count,
                       sizeof(*lists), resurrect_cmp);
    }

    max_entries = (entries_end - tempbuf) / sizeof(struct temp_file_entry) - 1;

    logf("Building numeric indices...");
    tmpr_start(tmpfd, sizeof(struct tagcache_header));

    while (entries_processed < h->entry_count && !USR_CANCEL)
    {
        int count = MIN(h->entry_count - entries_processed, max_entries);

        /* Read in as many entries as possible. */
        for (i = 0; i < count; i++)
        {
            struct temp_file_entry *tfe = &entrybuf[i];
            int datastart;

            /* Read in numeric data. */
            if (tmpr_read(tfe, sizeof(struct temp_file_entry)) !=
                sizeof(struct temp_file_entry))
            {
                logf("read fail #1");
                return false;
            }

            datastart = tmpr.at;

            /**
             * Read string data from the following tags:
             * - tag_filename
             * - tag_artist
             * - tag_album
             * - tag_title
             *
             * A crc32 hash is calculated from the read data
             * and stored back to the data offset field kept in memory.
             */
#define tmpdb_read_string_tag(tag) \
    tmpr.at = datastart + tfe->tag_offset[tag]; \
    if ((unsigned long)tfe->tag_length[tag] >= (unsigned long)build_idx_bufsz) \
    { \
        logf("read fail: buffer overflow"); \
        return false; \
    } \
    \
    if (tmpr_read(build_idx_buf, tfe->tag_length[tag]) != \
        tfe->tag_length[tag]) \
    { \
        logf("read fail #2"); \
        return false; \
    } \
    str_setlen(build_idx_buf, tfe->tag_length[tag]); \
    \
    tfe->tag_offset[tag] = crc_32(build_idx_buf, strlen(build_idx_buf), 0xffffffff); \
    tmpr.at = datastart

            tmpdb_read_string_tag(tag_filename);
            tmpdb_read_string_tag(tag_artist);
            tmpdb_read_string_tag(tag_album);
            tmpdb_read_string_tag(tag_title);

            /* Seek to the end of the string data. */
            tmpr.at += tfe->data_length;
        }

        /* Check if we can resurrect some deleted runtime statistics data. */
        if (lists)
            resurrect_batch(entrybuf, count, lists, resurrect_count);
        else if (resurrect_count > 0)
            resurrect_compare_all(entrybuf, count, old_count);

        /* Commit the data to the index. */
        for (i = 0; i < count && !USR_CANCEL; i++)
        {
            struct index_entry *idx =
                &commit_idx[old_count + entries_processed + i];

            for (j = 0; j < TAG_COUNT; j++)
            {
                if (!TAGCACHE_IS_NUMERIC(j))
                    continue;

                idx->tag_seek[j] = entrybuf[i].tag_offset[j];
            }
            idx->flag = entrybuf[i].flag & ~FLAG_RESTORED;

            bool new_song = false;
            if (entrybuf[i].flag & FLAG_RESTORED)
                ; /* its commit id is the old database's, 0 too */
            else if (idx->tag_seek[tag_commitid])
            {
                /* Data has been resurrected. */
                idx->flag |= FLAG_DIRTYNUM;
            }
            else if (tc_stat.ready && current_tcmh.commitid > 0
                     && !commit_first_build)
            {
                idx->tag_seek[tag_commitid] = current_tcmh.commitid;
                idx->flag |= FLAG_DIRTYNUM;
                new_song = true;
            }
            if (!idx->tag_seek[tag_dateadded])
                idx->tag_seek[tag_dateadded] =
                    date_added(idx->tag_seek[tag_mtime], new_song, now);
        }

        entries_processed += count;
        logf("%d/%" PRId32 " entries processed", entries_processed, h->entry_count);
    }

    return true;
}

/* the old titles build_index() takes in, once the commit knows the entries
   it leaves out (count_old_titles()); -1 before */
static long commit_titles = -1;

/* The old strings build_index() takes in of a tag whose file has the header
   tch (NULL for none), at most, kept the old entries it keeps: a unique
   tag's every name; a title of each entry kept, or of each counted; none of
   an unsorted tag, whose file it writes on. */
static long build_old_strings(int tag, const struct tagcache_header *tch,
                              long kept)
{
    if (!tch || !TAGCACHE_IS_SORTED(tag))
        return 0;
    if (TAGCACHE_IS_UNIQUE(tag))
        return tch->entry_count;
    if (commit_titles >= 0)
        return commit_titles;
    return MIN((long)tch->entry_count, kept);
}

/**
 * Return values:
 *     > 0   success
 *    == 0   temporary failure
 *     < 0   fatal error
 */
static int build_index(int index_type, struct tagcache_header *h, int tmpfd)
{
    int i;
    struct tagcache_header tch;
    const long old_count = commit_mh.tch.entry_count;
    int fd = -1;
    bool error = false;
    long old_n = 0; /* entries from the old tag file, sorted */
    /* the number of the first new entry, after the old ones kept */
#ifdef TAGCACHE_COMPACT
    const long new_base = old_count - compact.dropped;
#else
    const long new_base = old_count;
#endif

    logf("Building index: %d", index_type);

    /* Open the index file, which contains the tag names. A sorted one is
       only read: it is written anew. */
    fd = open_tag_fd(&tch, index_type, !TAGCACHE_IS_SORTED(index_type));

    /* the strings it takes in, the new and those of the old it keeps, as
       commit_tempbuf_need() counted them */
    commit_entry_count = h->entry_count + 1
        + build_old_strings(index_type, fd >= 0 ? &tch : NULL, new_base);

    if (fd >= 0)
    {
        logf("tch.datasize=%" PRId32, tch.datasize);
        lookup_buffer_depth = 1 +
        /* First part */ commit_entry_count +
        /* Second part */ (tch.datasize / TAGFILE_ENTRY_CHUNK_LENGTH);
    }
    else
    {
        lookup_buffer_depth = 1 +
        /* First part */ commit_entry_count +
        /* Second part */ 0;
    }

    logf("lookup_buffer_depth=%ld", lookup_buffer_depth);
    logf("commit_entry_count=%ld", commit_entry_count);

    /* Allocate buffer for all index entries from both old and new
     * tag files. */
    tempbufidx = 0;
    tempbuf_pos = commit_entry_count * sizeof(struct tempbuf_searchidx);

    /* Allocate lookup buffer. The first portion of commit_entry_count
     * contains the new tags in the temporary file and the second
     * part for locating entries already in the db.
     *
     *  New tags  Old tags
     * +---------+---------------------------+
     * |  index  | position/ENTRY_CHUNK_SIZE |  lookup buffer
     * +---------+---------------------------+
     *
     * Old tags are inserted to a temporary buffer with position:
     *     tempbuf_insert(position/ENTRY_CHUNK_SIZE, ...);
     * And new tags with index:
     *     tempbuf_insert(idx, ...);
     *
     * The buffer is sorted and written into tag file:
     *     tempbuf_sort(...);
     * leaving master index locations messed up.
     *
     * That is fixed using the lookup buffer for old tags:
     *     new_seek = tempbuf_find_location(old_seek, ...);
     * and for new tags:
     *     new_seek = tempbuf_find_location(idx);
     */
    lookup = (struct tempbuf_searchidx **)&tempbuf[tempbuf_pos];
    tempbuf_pos += lookup_buffer_depth * sizeof(void **);
    memset(lookup, 0, lookup_buffer_depth * sizeof(void **));

    /* and the chains by crc, a head for each entry or more */
    for (crc_mask = 1; crc_mask < (uint32_t)commit_entry_count; crc_mask <<= 1);
    crc_heads = (int32_t *)&tempbuf[tempbuf_pos];
    tempbuf_pos += crc_mask * sizeof(int32_t);
    crc_next = (int32_t *)&tempbuf[tempbuf_pos];
    tempbuf_pos += commit_entry_count * sizeof(int32_t);
    memset(crc_heads, 0xff, crc_mask * sizeof(int32_t));
    crc_mask--;

    /* And calculate the remaining data space used mainly for storing
     * tag data (strings). */
    tempbuf_left = tempbuf_size - tempbuf_pos - 8;
    if (tempbuf_left - TAGFILE_ENTRY_AVG_LENGTH * commit_entry_count < 0)
    {
        logf("Buffer way too small!");
        close(fd);
        return 0;
    }

    if (fd >= 0)
    {
        /**
         * If tag file contains unique tags (sorted index), we will load
         * it entirely into memory so we can resort it later for use with
         * chunked browsing.
         */
        if (TAGCACHE_IS_SORTED(index_type))
        {
            logf("loading tags...");
            tagr_start(fd);
            for (i = 0; i < tch.entry_count && !USR_CANCEL; i++)
            {
                struct tagfile_entry entry;
                int loc = tagr.at;
                bool ret;
                switch (tagr_read_entry_and_tag(&entry, build_idx_buf, build_idx_bufsz))
                {
                    case e_SUCCESS_LEN_ZERO: /* Skip deleted entries. */
                        continue;
                    case e_SUCCESS:
                         break;
                    case e_ENTRY_SIZEMISMATCH:
                        logf("read error #7");
                        close(fd);
                        return -2;
                    case e_TAG_TOOLONG:
                        logf("too long tag #3");
                        close(fd);
                        return -2;
                    case e_TAG_SIZEMISMATCH:
                        logf("read error #8");
                        close(fd);
                        return -2;
                }

#ifdef TAGCACHE_COMPACT
                /* the entry's new number: a name of its own goes with an
                   entry left out */
                if (entry.idx_id >= 0 && entry.idx_id < old_count)
                {
                    entry.idx_id = compact_index(entry.idx_id);
                    if (entry.idx_id < 0 && !TAGCACHE_IS_UNIQUE(index_type))
                        continue;
                }
#endif
                /**
                 * Save the tag and tag id in the memory buffer. Tag id
                 * is saved so we can later reindex the master lookup
                 * table when the index gets resorted.
                 */
                ret = tempbuf_insert(build_idx_buf, loc/TAGFILE_ENTRY_CHUNK_LENGTH
                                     + commit_entry_count, entry.idx_id,
                                     TAGCACHE_IS_UNIQUE(index_type));
                if (!ret)
                {
                    close(fd);
                    return -3;
                }
                do_timed_yield();
            }
            logf("done");
            old_n = tempbufidx;
        }
#ifdef TAGCACHE_COMPACT
        else if (compact.dropped)
        {
            /* the names of the entries kept, into a file of its own */
            const int newfd = compact_names(fd, &tch);
            close(fd);
            fd = newfd;
            if (fd < 0)
                return -2;
        }
#endif
        else
            tempbufidx = tch.entry_count;
    }
    else if (!TAGCACHE_IS_SORTED(index_type))
    {
        logf("Create New Index: %d", index_type);
        /**
         * Creating new index file to store the tags. No need to preload
         * anything whether the index type is sorted or not.
         *
         * Note: although we are creating a file under the db path, it must
         * already exist by this point so no mkdir is required.
         */
        fd = open_pathfmt(build_idx_buf, build_idx_bufsz,
                          O_WRONLY | O_CREAT | O_TRUNC,
                          "%s/" TAGCACHE_FILE_INDEX,
                          tc_stat.db_path, index_type);
        if (fd < 0)
        {
            logf(TAGCACHE_FILE_INDEX " open fail", index_type);
            return -2;
        }

        tch.magic = TAGCACHE_MAGIC;
        tch.entry_count = 0;
        tch.datasize = 0;

        if (write_tagcache_header(fd, &tch) != sizeof(struct tagcache_header))
        {
            logf("header write failed");
            close(fd);
            return -2;
        }
    }

    if (TAGCACHE_IS_SORTED(index_type))
    {
        /* the old file, now in the buffer, stays until the commit is done */
        if (fd >= 0)
            close(fd);
        fd = open_pathfmt(build_idx_buf, build_idx_bufsz,
                          O_WRONLY | O_CREAT | O_TRUNC,
                          "%s/" TAGCACHE_FILE_INDEX_NEW,
                          tc_stat.db_path, index_type);
        if (fd < 0)
        {
            logf(TAGCACHE_FILE_INDEX_NEW " open fail", index_type);
            return -2;
        }

        tch.magic = TAGCACHE_MAGIC;
        tch.entry_count = 0;
        tch.datasize = 0;

        if (write_tagcache_header(fd, &tch) != sizeof(struct tagcache_header))
        {
            logf("header write failed");
            close(fd);
            return -2;
        }
    }

    /**
     * Load new unique tags in memory to be sorted later and added
     * to the master lookup file.
     */
    if (TAGCACHE_IS_SORTED(index_type))
    {
        tmpr_start(tmpfd, sizeof(struct tagcache_header));
        /* h is the header of the temporary file containing new tags. */
        logf("inserting new tags...");
        for (i = 0; i < h->entry_count && !USR_CANCEL; i++)
        {
            struct temp_file_entry entry;

            if (tmpr_read(&entry, sizeof(struct temp_file_entry)) !=
                sizeof(struct temp_file_entry))
            {
                logf("read fail #3");
                error = true;
                goto error_exit;
            }

            /* Read data: a negative length (int16_t) is refused too */
            if ((unsigned long)entry.tag_length[index_type]
                >= (unsigned long)build_idx_bufsz)
            {
                logf("too long entry!");
                error = true;
                goto error_exit;
            }

            tmpr.at += entry.tag_offset[index_type];
            if (tmpr_read(build_idx_buf, entry.tag_length[index_type]) !=
                entry.tag_length[index_type])
            {
                logf("read fail #4");
                error = true;
                goto error_exit;
            }
            str_setlen(build_idx_buf, entry.tag_length[index_type]);

#if defined(PLUGIN)
            if (user_check_tag(index_type, build_idx_buf))
#endif /*defined(PLUGIN)*/
            {
                if (TAGCACHE_IS_UNIQUE(index_type))
                    error = !tempbuf_insert(build_idx_buf, i, -1, true);
                else
                    error = !tempbuf_insert(build_idx_buf, i,
                                            new_base + i, false);

                if (error)
                {
                    logf("insert error");
                    goto error_exit;
                }
            }
            /* Skip to next. */
            tmpr.at += entry.data_length - entry.tag_offset[index_type] -
                       entry.tag_length[index_type];
            do_timed_yield();
        }
        logf("done");


        /* Sort the buffer data and write it to the index file. */
        i = tempbuf_sort(fd, old_n);
        if (i < 0)
            goto error_exit;
        logf("sorted %d tags", i);

        /**
         * Now update all indexes in the master lookup file.
         */
        logf("updating indices...");
        for (i = 0; i < old_count && !USR_CANCEL; i++)
        {
            struct index_entry *e = &commit_idx[i];

            /* We can just ignore deleted entries. */
            if (e->flag & FLAG_DELETED)
                continue;

            e->tag_seek[index_type] = tempbuf_find_location(
                e->tag_seek[index_type]/TAGFILE_ENTRY_CHUNK_LENGTH
                + commit_entry_count);

            if (e->tag_seek[index_type] < 0)
            {
                logf("update error: %" PRId32 "/%d/%ld",
                     e->flag, i, old_count);
                error = true;
                goto error_exit;
            }

            do_timed_yield();
        }
        logf("done");
    }

    /**
     * Walk through the temporary file containing the new tags.
     */
    // build_normal_index(h, tmpfd, masterfd, idx);
    logf("updating new indices...");
    tmpr_start(tmpfd, sizeof(struct tagcache_header));
    off_t fd_pos = lseek(fd, 0, SEEK_END);
    tagfile_wbuf_used = 0;
    for (i = 0; i < h->entry_count && !USR_CANCEL; i++)
    {
        struct index_entry *e = &commit_idx[old_count + i];

        if (!TAGCACHE_IS_SORTED(index_type))
        {
            struct temp_file_entry entry;
            struct tagfile_entry fe;

            if (tmpr_read(&entry, sizeof(struct temp_file_entry)) !=
                sizeof(struct temp_file_entry))
            {
                logf("read fail #7");
                error = true;
                break ;
            }

            /* Read data: a negative length (int16_t) is refused too */
            if ((unsigned long)entry.tag_length[index_type]
                >= (unsigned long)build_idx_bufsz)
            {
                logf("too long entry!");
                logf("length=%d", entry.tag_length[index_type]);
                logf("pos=0x%02lx", (unsigned long) tmpr.at);
                error = true;
                break ;
            }

            tmpr.at += entry.tag_offset[index_type];
            if (tmpr_read(build_idx_buf, entry.tag_length[index_type]) !=
                entry.tag_length[index_type])
            {
                logf("read fail #8");
                logf("offset=0x%02" PRIx32, entry.tag_offset[index_type]);
                logf("length=0x%02x", entry.tag_length[index_type]);
                error = true;
                break ;
            }

            /* Write to index file. */
            e->tag_seek[index_type] = fd_pos;
            fe.tag_length = entry.tag_length[index_type];
            fe.idx_id = new_base + i;
            struct tagfile_entry swapped = fe;
            swap_tagfile_entry(&swapped);
            if (!tagfile_wbuf_put(fd, &swapped, sizeof(swapped))
                || !tagfile_wbuf_put(fd, build_idx_buf, fe.tag_length))
            {
                logf("write fail #9");
                error = true;
                break ;
            }
            fd_pos += sizeof(fe) + fe.tag_length;
            tempbufidx++;

            /* Skip to next. */
            tmpr.at += entry.data_length - entry.tag_offset[index_type] -
                       entry.tag_length[index_type];
        }
        else
        {
            /* Locate the correct entry from the sorted array. */
            e->tag_seek[index_type] = tempbuf_find_location(i);
            if (e->tag_seek[index_type] < 0)
            {
                logf("entry not found (%d)", i);
                error = true;
                break ;
            }
        }

        do_timed_yield();
    }
    logf("done");

    if (!TAGCACHE_IS_SORTED(index_type) && !tagfile_wbuf_flush(fd))
        error = true;
    /* Finally write the header. */
    tch.magic = TAGCACHE_MAGIC;
    tch.entry_count = tempbufidx;
    tch.datasize = lseek(fd, 0, SEEK_END) - sizeof(struct tagcache_header);
    lseek(fd, 0, SEEK_SET);
    write_tagcache_header(fd, &tch);

    if (index_type != tag_filename)
        h->datasize += tch.datasize;
    logf("s:%d/%" PRId32 "/%" PRId32, index_type, tch.datasize, h->datasize);
    error_exit:

    close(fd);

    if (error)
        return -2;

    return 1;
}

/* the bytes of each tag's strings in the scan's file (temp_file_whole()) */
static long temp_tag_bytes[TAG_COUNT];

/* What build_index() takes of the buffer for a tag, at most. A build that
 * found too little half way had rewritten the tags before it, and the commit
 * done again then put the new entries of those in twice. h is the temporary
 * file's header, kept the old entries the commit keeps. */
static size_t commit_tempbuf_need(int tag, const struct tagcache_header *h,
                                  long kept)
{
    struct tagcache_header tch;
    long datasize = 0;
    int fd = open_tag_fd(&tch, tag, false);
    if (fd >= 0)
    {
        datasize = tch.datasize;
        close(fd);
    }
    size_t entries = h->entry_count + 1
                     + build_old_strings(tag, fd >= 0 ? &tch : NULL, kept);
    size_t depth = 1 + entries + datasize / TAGFILE_ENTRY_CHUNK_LENGTH;
    size_t heads = 1;
    while (heads < entries)
        heads <<= 1;
    size_t need = entries * sizeof(struct tempbuf_searchidx)
                  + depth * sizeof(void **)
                  + (heads + entries) * sizeof(int32_t) + 8;
    /* the strings, old and new, with a crc, an id list and alignment for
       each, and their Sort fields, or what build_index() asks for anyway */
    size_t strings = TAGCACHE_IS_SORTED(tag) ?
        datasize + temp_tag_bytes[tag] + entries * (4 + 12 + 4) : 0;
#ifdef TAGCACHE_SORT_FIELDS
    if (strings)
        strings += sort_values_size;
#endif
    return need + MAX(strings, TAGFILE_ENTRY_AVG_LENGTH * entries);
}

#ifdef TAGCACHE_SORT_FIELDS
/* a file of Sort fields, at path or the database's file of that name, past
   its header: -1 for none */
static int open_sort_file(const char *path, bool in_db,
                          struct tagcache_sort_header *h)
{
    char buf[MAX_PATH];
    int fd = in_db ? open_pathfmt(buf, sizeof(buf), O_RDONLY, "%s/%s",
                                  tc_stat.db_path, path)
                   : open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    if (read(fd, h, sizeof(*h)) != sizeof(*h) || h->magic != TAGCACHE_SORT_MAGIC
        || h->version != TAGCACHE_SORT_VERSION || h->count > 0x100000)
    {
        close(fd);
        return -1;
    }
    return fd;
}

/* the crc of Finder's Sort fields, 0 for none */
static uint32_t finder_sort_crc(void)
{
    struct tagcache_sort_header h;
    int fd = open_sort_file(TAGCACHE_SORT_FINDER, false, &h);
    if (fd < 0)
        return 0;
    close(fd);
    return h.crc;
}

static int cmp_sort_pair(const void *p1, const void *p2)
{
    const struct sort_pair *a = p1, *b = p2;
    if (a->tag != b->tag)
        return a->tag < b->tag ? -1 : 1;
    if (a->crc != b->crc)
        return a->crc < b->crc ? -1 : 1;
    return a->from < b->from ? -1 : a->from > b->from;
}

static const struct {
    const char *path;
    bool in_db;
    uint8_t from;
} sort_files[] = {
    { TAGCACHE_SORT_FINDER, false, SORT_FROM_FINDER },
    { TAGCACHE_FILE_SORT_SCAN, true, SORT_FROM_SCAN },
    { TAGCACHE_FILE_SORT, true, SORT_FROM_FILES },
};

/* what load_sort_pairs() takes, with its values (sort_values_size), at
   most, by the files' headers */
static size_t sort_pairs_need(void)
{
    size_t bytes = 0, count = 0;
    for (size_t k = 0; k < ARRAYLEN(sort_files); k++)
    {
        struct tagcache_sort_header h;
        const int fd = open_sort_file(sort_files[k].path, sort_files[k].in_db,
                                      &h);
        if (fd < 0)
            continue;
        bytes += MAX(ffilesize(fd) - (off_t)sizeof(h), 0);
        count += h.count;
        close(fd);
    }
    return count * sizeof(struct sort_pair) + 2 * ALIGN_UP(bytes, 4) + 1024;
}

/* The pairs of the three files of Sort fields into the end of the commit's
   buffer, below the master file: false if they don't fit. Small: 24 pairs in
   a library of 13,000 songs, 1 KB, and some 12,000 in one with a reading of
   every name, 0.8 MB. */
static bool load_sort_pairs(void)
{
    int fds[ARRAYLEN(sort_files)];
    long sizes[ARRAYLEN(sort_files)];
    /* each file's pairs, as its header counts them: a scan's checkpoint
       (scan_checkpoint()) leaves more after them, which aren't counted */
    uint32_t counts[ARRAYLEN(sort_files)];
    size_t bytes = 0, count = 0;
    sort_pairs = NULL;
    sort_pair_count = 0;
    sort_values_size = 0;
    sort_finder_crc = 0;
    sort_files_kept = false;
    for (size_t k = 0; k < ARRAYLEN(sort_files); k++)
    {
        struct tagcache_sort_header h;
        fds[k] = open_sort_file(sort_files[k].path, sort_files[k].in_db, &h);
        sizes[k] = 0;
        counts[k] = 0;
        if (fds[k] < 0)
            continue;
        sizes[k] = ffilesize(fds[k]) - sizeof(h);
        bytes += MAX(sizes[k], 0);
        counts[k] = h.count;
        count += h.count;
        if (sort_files[k].from == SORT_FROM_FINDER)
            sort_finder_crc = h.crc;
        else
            sort_files_kept = true;
    }
    const size_t need = count * sizeof(struct sort_pair) + ALIGN_UP(bytes, 4);
    bool ok = need + 1024 <= (size_t)tempbuf_size;
    if (ok && count > 0)
    {
        char *room = (char *)ALIGN_DOWN(tempbuf + tempbuf_size - need, 4);
        tempbuf_size = (room - tempbuf) & ~0x03;
        sort_pairs = (struct sort_pair *)room;
        char *data = (char *)(sort_pairs + count);
        for (size_t k = 0; k < ARRAYLEN(sort_files); k++)
        {
            if (fds[k] < 0 || sizes[k] <= 0
                || read(fds[k], data, sizes[k]) != sizes[k])
                continue;
            const char *p = data, *end = data + sizes[k];
            for (uint32_t n = 0; n < counts[k]
                 && end - p >= TAGCACHE_SORT_PAIR_HEAD; n++)
            {
                const unsigned char *head = (const unsigned char *)p;
                const int tag = head[0];
                const long name_size = head[1] | head[2] << 8;
                const long value_size = head[3] | head[4] << 8;
                const char *name = p + TAGCACHE_SORT_PAIR_HEAD;
                const char *value = name + name_size;
                if (name_size < 2 || value_size < 2 || value_size > end - value
                    || name[name_size - 1] || value[value_size - 1])
                    break;
                if (tag < TAG_COUNT && TAGCACHE_IS_SORTED(tag))
                {
                    sort_pairs[sort_pair_count++] = (struct sort_pair){
                        name_crc(name), name, value, tag, sort_files[k].from,
                        false
                    };
                    sort_values_size += value_size;
                }
                p = value + value_size;
            }
            data += sizes[k];
        }
        qsort(sort_pairs, sort_pair_count, sizeof(*sort_pairs), cmp_sort_pair);
    }
    for (size_t k = 0; k < ARRAYLEN(sort_files); k++)
    {
        if (fds[k] >= 0)
            close(fds[k]);
    }
    return ok;
}

/* The Sort fields of files' tags that the commit found names for, those the
   scan found over those kept, as the database's next ones: a song gone with
   the last of its name takes its pair with it. Put in place with the tag
   files (commit_swap()). */
static bool write_sort_files(void)
{
    if (!sort_files_kept)
        return true;
    int fd = open_db_fd(TAGCACHE_FILE_SORT_NEW, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return false;
    struct tagcache_sort_header h = {
        TAGCACHE_SORT_MAGIC, TAGCACHE_SORT_VERSION, 0, 0xffffffff, 0, 0
    };
    bool ok = write(fd, &h, sizeof(h)) == sizeof(h);
    tagfile_wbuf_used = 0;
    for (long i = 0; ok && i < sort_pair_count; i++)
    {
        const struct sort_pair *p = &sort_pairs[i];
        if (p->from == SORT_FROM_FINDER || !p->used)
            continue;
        /* the first of a name, the scan's if it has one */
        bool first = true;
        for (long j = i - 1; first && j >= 0 && sort_pairs[j].tag == p->tag
                             && sort_pairs[j].crc == p->crc; j--)
        {
            first = sort_pairs[j].from == SORT_FROM_FINDER
                    || strcasecmp(sort_pairs[j].name, p->name);
        }
        unsigned char head[TAGCACHE_SORT_PAIR_HEAD];
        const size_t name_size = strlen(p->name) + 1;
        const size_t value_size = strlen(p->value) + 1;
        if (!first || !tagcache_sort_pair_head(head, p->tag, name_size,
                                               value_size))
            continue;
        h.crc = crc_32(head, sizeof(head), h.crc);
        h.crc = crc_32(p->name, name_size, h.crc);
        h.crc = crc_32(p->value, value_size, h.crc);
        ok = tagfile_wbuf_put(fd, head, sizeof(head))
             && tagfile_wbuf_put(fd, p->name, name_size)
             && tagfile_wbuf_put(fd, p->value, value_size);
        h.count++;
    }
    ok = ok && tagfile_wbuf_flush(fd) && lseek(fd, 0, SEEK_SET) == 0
         && write(fd, &h, sizeof(h)) == sizeof(h);
    if (close(fd) < 0)
        ok = false;
    return ok;
}

/* The commit's database is sorted by the rules and the Sort fields it had:
   put in place with its files (commit_swap()), so that a commit finished or
   undone after a reboot has the mark of its files. With the letters noted as
   they were written. */
static bool write_order_mark(int32_t commitid)
{
    const struct order_mark mark = {
        ORDER_MAGIC, ORDER_RULES(commit_first, commit_sort_fields), commitid,
        sort_finder_crc
    };
    int fd = open_db_fd(TAGCACHE_FILE_ORDER_NEW, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return false;
    const bool ok = write(fd, &mark, sizeof(mark)) == sizeof(mark)
                    && write(fd, &initials, sizeof(initials)) == sizeof(initials);
    return close(fd) == 0 && ok;
}

/* Quick Scroll's letters from the order's mark, if it's of the database as it
   is: at boot, and after a commit that didn't go through, which may have
   noted some of its own */
static void initials_load(void)
{
    initials_commit = -1;
    struct master_header mh;
    int fd = open_master_fd(&mh, false);
    if (fd < 0)
        return;
    close(fd);
    struct order_mark mark;
    fd = open_db_fd(TAGCACHE_FILE_ORDER, O_RDONLY);
    if (fd < 0)
        return;
    bool ok = read(fd, &mark, sizeof(mark)) == sizeof(mark)
              && mark.magic == ORDER_MAGIC
              && ORDER_VERSION(mark.rules) == SORTKEY_RULES_VERSION
              && mark.commitid == mh.commitid
              && read(fd, &initials, sizeof(initials)) == sizeof(initials);
    close(fd);
    for (size_t i = 0; ok && i < INITIAL_TAGS; i++)
        ok = initials.count[i] <= INITIALS_PER_TAG;
    if (ok)
        initials_commit = mark.commitid;
}

/* The alphabets the tag files were sorted with first, as their mark says,
   which the lists go by: none without a mark of these rules and of this
   database, as the files of an older firmware, the commit's plugin or the
   PC's tool have, which sort with none. At boot, after a commit a reboot cut
   short is done or undone. And whether by the Sort fields, not known then. */
static void order_first_load(void)
{
    struct master_header mh;
    struct order_mark mark;
    unsigned first = 0;
    db_sort_fields = -1;
    int fd = open_master_fd(&mh, false);
    if (fd >= 0)
    {
        close(fd);
        fd = open_db_fd(TAGCACHE_FILE_ORDER, O_RDONLY);
    }
    if (fd >= 0)
    {
        if (read(fd, &mark, sizeof(mark)) == sizeof(mark)
            && mark.magic == ORDER_MAGIC
            && ORDER_VERSION(mark.rules) == SORTKEY_RULES_VERSION
            && mark.commitid == mh.commitid)
        {
            first = ORDER_FIRST(mark.rules);
            db_sort_fields = ORDER_FIELDS(mark.rules);
        }
        close(fd);
    }
    sortkey_set_first(first);
}

/* the alphabets the menu language has first, which a commit sorts with */
static unsigned language_first(void)
{
    return sortkey_language_first((const char *)global_settings.lang_file);
}

/* and whether it sorts by the Sort fields: Settings > Use Sort Fields */
static bool sort_fields_wanted(void)
{
    return global_settings.use_sort_fields;
}

/* Songs taken out of the database, and the counts of a changelog, leave the
   others in their order, but count as a commit for what's made from it (its
   commit id from from to current_tcmh's): the order's mark goes with them, or
   the next boot sorted it again for nothing */
static void order_mark_follow(int32_t from)
{
    struct order_mark mark;
    int fd = open_db_fd(TAGCACHE_FILE_ORDER, O_RDWR);
    if (fd < 0)
        return;
    if (read(fd, &mark, sizeof(mark)) == sizeof(mark)
        && mark.magic == ORDER_MAGIC && mark.commitid == from)
    {
        mark.commitid = current_tcmh.commitid;
        if (lseek(fd, 0, SEEK_SET) != 0
            || write(fd, &mark, sizeof(mark)) != sizeof(mark))
            mark.magic = 0;
    }
    if (close(fd) < 0 || mark.magic != ORDER_MAGIC)
    {
        remove_db_file(TAGCACHE_FILE_ORDER);
        initials_commit = -1;
    }
    /* and the letters, which are of the same places */
    else if (initials_commit == from)
        initials_commit = mark.commitid;
}
#endif /* TAGCACHE_SORT_FIELDS */

/* The letter a name for a tag is listed under, Quick Scroll's, by its place
   in the tag's file: 0 if it isn't known. From memory, without a read. */
ucschar_t tagcache_initial(int tag, long seek)
{
#ifdef TAGCACHE_SORT_FIELDS
    const int slot = initial_slot(tag);
    if (slot < 0 || initials_commit < 0
        || initials_commit != current_tcmh.commitid)
        return 0;
    const int32_t *seeks = initials.seek[slot];
    const int n = initials.count[slot];
    if (n == 0 || seek < seeks[0])
        return 0;
    /* the last letter that begins where it is or before */
    int lo = 0, hi = n - 1;
    while (lo < hi)
    {
        const int mid = (lo + hi + 1) / 2;
        if (seeks[mid] <= seek)
            lo = mid;
        else
            hi = mid - 1;
    }
    return initials.letter[slot][lo];
#else
    (void)tag;
    (void)seek;
    return 0;
#endif
}

/* A commit on disk until it is done. While it builds the new files, a
   reboot undoes it, and the temporary file is committed again; once it puts
   them in place, a reboot finishes that. */
enum { JOURNAL_BUILDING = 1, JOURNAL_SWAPPING };

struct commit_journal
{
    int32_t magic;
    int32_t state;
    int32_t fresh;  /* no database before, so undoing removes it */
    /* the tag files written to in place, as they were: their sizes, -1 for
       none, and their headers */
    int32_t size[TAG_COUNT];
    struct tagcache_header hdr[TAG_COUNT];
};

static bool write_journal(const struct commit_journal *j)
{
    int fd = open_db_fd(TAGCACHE_FILE_JOURNAL, O_WRONLY | O_CREAT);
    if (fd < 0)
        return false;
    bool ok = write(fd, j, sizeof(*j)) == sizeof(*j);
    close(fd);
    return ok;
}

/* puts the new files in place of the old ones, and lets the temporary file
   go; moved, if not NULL: the new master is in place, even where a later
   step failed */
static bool commit_swap(bool *moved)
{
    char from[32], to[32];

    const bool master = rename_db_file(TAGCACHE_FILE_MASTER_NEW,
                                       TAGCACHE_FILE_MASTER) >= 0;
    if (moved)
        *moved = master;
    if (!master && errno != ENOENT)
        return false;
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        /* the names' file is new where entries were left out */
        if (!TAGCACHE_IS_SORTED(tag) && tag != tag_filename)
            continue;
        snprintf(from, sizeof(from), TAGCACHE_FILE_INDEX_NEW, tag);
        snprintf(to, sizeof(to), TAGCACHE_FILE_INDEX, tag);
        if (rename_db_file(from, to) < 0 && errno != ENOENT)
            return false;
    }
#ifdef TAGCACHE_SORT_FIELDS
    if (rename_db_file(TAGCACHE_FILE_SORT_NEW, TAGCACHE_FILE_SORT) < 0
        && errno != ENOENT)
        return false;
    if (rename_db_file(TAGCACHE_FILE_ORDER_NEW, TAGCACHE_FILE_ORDER) < 0
        && errno != ENOENT)
        return false;
#endif
    remove_scan_files();
    remove_db_file(TAGCACHE_FILE_JOURNAL);
    return true;
}

/* j is NULL when the journal itself was cut short, before anything else
   was written */
static void commit_undo(const struct commit_journal *j)
{
    char name[32];

    remove_db_file(TAGCACHE_FILE_MASTER_NEW);
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (!TAGCACHE_IS_SORTED(tag) && tag != tag_filename)
            continue;
        snprintf(name, sizeof(name), TAGCACHE_FILE_INDEX_NEW, tag);
        remove_db_file(name);
    }
#ifdef TAGCACHE_SORT_FIELDS
    remove_db_file(TAGCACHE_FILE_SORT_NEW);
    remove_db_file(TAGCACHE_FILE_ORDER_NEW);
#endif

    if (j && j->fresh)
        remove_files();
    else if (j)
    {
        for (int tag = 0; tag < TAG_COUNT; tag++)
        {
            if (TAGCACHE_IS_NUMERIC(tag) || TAGCACHE_IS_SORTED(tag))
                continue;
            snprintf(name, sizeof(name), TAGCACHE_FILE_INDEX, tag);
            if (j->size[tag] < 0)
            {
                remove_db_file(name);
                continue;
            }
            int fd = open_db_fd(name, O_RDWR);
            if (fd >= 0)
            {
                ftruncate(fd, j->size[tag]);
                write(fd, &j->hdr[tag], sizeof(j->hdr[tag]));
                close(fd);
            }
        }
    }
    remove_db_file(TAGCACHE_FILE_JOURNAL);
}

/* Undoes or finishes a commit a reboot cut short */
static void commit_recover(void)
{
    struct commit_journal j;
    int fd = open_db_fd(TAGCACHE_FILE_JOURNAL, O_RDONLY);
    if (fd < 0)
        return;
    bool whole = read(fd, &j, sizeof(j)) == sizeof(j)
                 && j.magic == TAGCACHE_MAGIC;
    close(fd);

    logf("commit cut short, %s", whole && j.state == JOURNAL_SWAPPING ?
         "finishing it" : "undoing it");
    if (whole && j.state == JOURNAL_SWAPPING)
        commit_swap(NULL);
    else
        commit_undo(whole ? &j : NULL);
#ifdef TAGCACHE_COMPACT
    /* counted by the boot of the master before, maybe not this one */
    dead_entries = -1;
#endif
}

/* the master file into commit_idx, which has room for capacity entries,
   and the new ones of the temporary file h after them */
static bool load_master(bool fresh, long capacity,
                        const struct tagcache_header *h)
{
    long count = 0;
    if (fresh)
    {
        /* Just to be sure we are clean. */
        remove_files();
        memset(&commit_mh, 0, sizeof(commit_mh));
        commit_mh.tch = *h;
        commit_mh.tch.entry_count = 0;
        commit_mh.tch.datasize = 0;
        commit_mh.dirty = true;
        restore_numbers(&commit_mh);
    }
    else
    {
        int fd = open_master_fd(&commit_mh, false);
        if (fd < 0)
            return false;
        count = commit_mh.tch.entry_count;
        bool ok = count + h->entry_count <= capacity
                  && read_index_entries(fd, commit_idx, count)
                     == (ssize_t)(count * sizeof(struct index_entry));
        close(fd);
        if (!ok)
            return false;
    }
    memset(&commit_idx[count], 0, h->entry_count * sizeof(struct index_entry));
    return true;
}

/* the master file from memory, under the new name */
static bool write_master(struct master_header *mh)
{
    int fd = open_db_fd(TAGCACHE_FILE_MASTER_NEW,
                        O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return false;
    mh->header_size = sizeof(struct master_header);
    mh->entry_size = sizeof(struct index_entry);
    ssize_t size = mh->tch.entry_count * sizeof(struct index_entry);
    bool ok = write_master_header(fd, mh) == sizeof(*mh)
              && write_index_entries(fd, commit_idx, mh->tch.entry_count)
                 == size;
    close(fd);
    return ok;
}

#if !defined(PLUGIN)
/* the replaced entries after the file's magic, through the temporary file's
   buffer: between the scan's file checked whole and the indices built, which
   start their reads of it again */
static void replaced_read_start(struct bufread *r, int fd)
{
    br_start(r, fd, sizeof(int32_t), tmpr_buf, sizeof(tmpr_buf));
}

/* The entries the scan's file replaces (TAGCACHE_FILE_REPLACED), deleted as
   the commit of a database there before begins: each if it's still the one
   the scan saw (a commit cut short and done again finds it deleted). Then
   the strings no entry uses any more, in one pass over each tag file, with
   the commit's buffer as room, as it holds all the memory there is by now:
   also when the list has entries but none is left to delete, as a cut may
   have come between the two, and when a pass before failed
   (TAGCACHE_FILE_SWEEP). A string left behind is listed (Songs reads the
   titles' file whole) and taken again by a name of another case
   (tempbuf_insert()). The commit goes on whatever comes of it: a pass that
   fails, as for a file that can't be read or written, is noted, owed to the
   next commit, and keeps the import's digests from going in
   (itunesdb_tags_hold()), so that the songs whose names it left are
   compared again. Without the room, which the commit's checks of its tags
   leave it (commit_tempbuf_need()), each entry's strings are looked at as it
   goes, as a scan did before. Not with the database in memory: the commit
   has taken its room. False only if the master, which the commit has just
   opened to read, can't be opened to write, as with no file descriptor
   left: the commit is then put off, its file and the list kept, as its
   entries' old ones are still there. */
static bool commit_replaced(void)
{
    int fd = open_db_fd(TAGCACHE_FILE_REPLACED, O_RDONLY);
    int32_t magic;
    if (fd >= 0 && (read(fd, &magic, sizeof(magic)) != sizeof(magic)
                    || magic != TAGCACHE_MAGIC))
    {
        /* none written whole, as the first flush writes it */
        close(fd);
        fd = -1;
    }
    const bool owed = db_file_exists(TAGCACHE_FILE_SWEEP);
    if (fd < 0 && !owed)
        return true;
    struct master_header mh;
    const int masterfd = open_master_fd(&mh, true);
    if (masterfd < 0)
    {
        if (fd >= 0)
            close(fd);
        health_note("library commit put off: the database not opened to "
                    "write, errno %d; the entries it replaces kept for the "
                    "next try", errno);
        return false;
    }
    const long count = mh.tch.entry_count;
    const long room = tempbuf_size / (long)sizeof(int32_t);
    const bool pass = room >= count;
    int fds[TAG_COUNT];
    for (int tag = 0; tag < TAG_COUNT; tag++)
        fds[tag] = -1;
    long listed = 0, deleted = 0;
    struct replaced_entry e;
    struct bufread r;
    replaced_read_start(&r, fd);
    while (fd >= 0 && br_read(&r, &e, sizeof(e)) == sizeof(e))
    {
        struct index_entry idx;
        listed++;
        if (e.idx_id >= 0 && e.idx_id < count
            && get_index(masterfd, e.idx_id, &idx, false)
            && idx.tag_seek[tag_filename] == e.name_seek
            && idx.tag_seek[tag_mtime] == e.mtime
            && delete_entry_in(e.idx_id, masterfd, count, fds, pass))
            deleted++;
        do_timed_yield();
    }
    /* without the room, each deletion has looked at its own strings; one a
       pass before owed is left owed */
    const char *failed = NULL;
    if (pass && (listed > 0 || owed))
        failed = sweep_unused_tags_in(masterfd, count, fds, (int32_t *)tempbuf,
                                      room);
    else if (owed)
        failed = "no room";
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (fds[tag] >= 0)
            close(fds[tag]);
    }
    close(masterfd);
    if (fd >= 0)
        close(fd);
    if (!failed)
        remove_db_file(TAGCACHE_FILE_SWEEP);
    else
    {
        const int marker = open_db_fd(TAGCACHE_FILE_SWEEP,
                                      O_WRONLY | O_CREAT | O_TRUNC);
        if (marker >= 0)
            close(marker);
#ifndef __PCTOOL__
        itunesdb_tags_hold();
#endif
        health_note("library commit: strings of the songs added again left "
                    "(%s; %ld listed, %ld deleted), owed to the next commit",
                    failed, listed, deleted);
    }
    logf("replaced: %ld of %ld", deleted, listed);
    return true;
}

/* and in commit_idx, those deleted so: their statistics went with their new
   entries (FLAG_RESTORED), and resurrect no other */
static void commit_replaced_mark(long count)
{
    const int fd = open_db_fd(TAGCACHE_FILE_REPLACED, O_RDONLY);
    if (fd < 0)
        return;
    int32_t magic;
    struct replaced_entry e;
    if (read(fd, &magic, sizeof(magic)) == sizeof(magic)
        && magic == TAGCACHE_MAGIC)
    {
        struct bufread r;
        replaced_read_start(&r, fd);
        while (br_read(&r, &e, sizeof(e)) == sizeof(e))
        {
            if (e.idx_id >= 0 && e.idx_id < count
                && (commit_idx[e.idx_id].flag & FLAG_DELETED))
                commit_idx[e.idx_id].flag |= FLAG_RESURRECTED;
        }
    }
    close(fd);
}
#endif /* !PLUGIN */

/* The last commit put off for want of memory that a reboot doesn't give,
   which Music says what to do about (root_menu.c): one at the start of the
   database's thread, with the boot's memory before main() takes the rest;
   one after it whose file the next boot would try again after it too, as
   an import's (iTunesDB changed or its pass due, or a restore); or any for
   the rest of a boot whose start commit was put off so (boot_commit_short).
   A file of new songs otherwise waits for the next boot's start, which has
   more memory, as one of the check outside Finder's folder or of a library
   without iTunesDB: without a library Music says to reboot. The commit has
   taken the database's memory and the dircache's before it is put off, but
   for music playing (commit()). */
static bool commit_no_memory;
/* and the scan's files dropped for it at the commit's end
   (commit_put_off_for_memory()) */
static bool commit_memory_drop;
/* this boot's start commit was put off for want of memory: no reboot helps
   for the rest of the boot either, so that the start commit is tried at most
   every other boot */
static bool boot_commit_short;
/* songs of an update left out of the library there is, for want of memory:
   said once, at the end of Updating Library. For each sync's import; for a
   check after USB once a boot, as each connection finds the same songs
   outside Finder's folder again; never for the boot's own check, which finds
   them at each boot */
static bool memory_note;
static bool memory_note_due;
static bool usb_since_check; /* a USB connection since the last check */
static bool outside_noted;   /* a check has said it this boot */
/* this update left songs out of the library: its import goes on without
   them, and doesn't forget a restore (Q_IMPORT_ITUNES); the next boot does,
   once iTunesDB is imported (tagcache_init()) */
static bool update_left_out;

bool tagcache_commit_no_memory(void)
{
    return commit_no_memory;
}

bool tagcache_take_no_memory_note(void)
{
    const bool was = memory_note;
    memory_note = false;
    return was;
}

/* what didn't fit, the entries there were and those new, the memory taken
   (commit()) */
static void commit_put_off_for_memory(const char *what, long count,
                                      long new_entries, size_t room)
{
    tc_stat.commit_delayed = true;
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    const bool reboot_helps = tc_stat.initialized && !boot_commit_short
        && !itunesdb_changed() && !itunesdb_pass_due() && !tagcache_restoring();
    /* the start commit has the boot's memory */
    if (!tc_stat.initialized)
        boot_commit_short = true;
    commit_no_memory = !reboot_helps;
    /* The files go, as for want of room on the disk. Tried again as they
       are, they'd fail the same way, the scan skipped for them, and no
       import would go through: removals, counts and Play Counts would wait
       for good, as songs removed don't make a database's index smaller.
       Without a database, the next import or scan reads the disk as it is
       then; a restore keeps its old database set aside meanwhile. With one,
       the import goes on without the new songs, which the next sync's scan
       finds again; and as iTunesDB's tags of them, and of songs it would
       have added again, aren't the database's, the import's digests of them
       don't go in (itunesdb_tags_hold()), for the next import to make their
       records again. Said once, at the end of Updating Library; not for a
       resort's commit, which has no new songs.
       Known limit: a song moved in such a sync, as Finder writes a retagged
       song under a new name, loses its old entry: the import finds the old
       path gone, while its new entry was in the files dropped. It comes
       back at the sync that adds it with iTunesDB's plays, rating and date
       added, but without its last play, play time and resume place, unless
       resurrection matches it (build_numeric_indices()). Keeping the old
       entry would leave a row that doesn't play. */
    commit_memory_drop = commit_no_memory;
    if (commit_memory_drop && new_entries > 0
        && db_file_exists(TAGCACHE_FILE_MASTER))
    {
        itunesdb_tags_hold();
        update_left_out = true;
        if (memory_note_due)
        {
            memory_note = true;
            if (scan_outside)
                outside_noted = true;
        }
    }
    health_note("library commit put off for memory: %s, %ld entries and %ld"
                " new in %lu KB%s", what, count, new_entries,
                (unsigned long)(room / 1024), commit_memory_drop ?
                "; its files dropped" : "; kept for the next boot's start");
#else
    (void)what; (void)count; (void)new_entries; (void)room;
#endif
}

/* Whether every entry of the scan's file is as the build reads it
   (build_index(), build_numeric_indices()): its data within the file, and
   each string within its data at a length the build takes. The scan writes
   each string after the one before, none past TAG_MAXLEN + 1
   (check_if_empty()), and the data as long as they are, so another entry is
   the file's damage: kept, its commit failed at every boot, and while it
   waited each scan was skipped, Finder's imports with it. Looked at before
   the commit changes anything: commit_replaced() deletes the old entries of
   the files the scan added again. */
static bool temp_file_whole(int tmpfd, const struct tagcache_header *h,
                            off_t size)
{
    memset(temp_tag_bytes, 0, sizeof(temp_tag_bytes));
    tmpr_start(tmpfd, sizeof(struct tagcache_header));
    for (long i = 0; i < h->entry_count; i++)
    {
        struct temp_file_entry e;
        if (tmpr_read(&e, sizeof(e)) != sizeof(e) || e.data_length < 0
            || e.data_length > size - tmpr.at)
            return false;
        for (int tag = 0; tag < TAG_COUNT; tag++)
        {
            if (TAGCACHE_IS_NUMERIC(tag))
                continue;
            const long length = e.tag_length[tag];
            if ((unsigned long)length >= (unsigned long)build_idx_bufsz
                || e.tag_offset[tag] < 0
                || e.tag_offset[tag] > e.data_length - length)
                return false;
            temp_tag_bytes[tag] += length;
        }
        tmpr.at += e.data_length;
        do_timed_yield();
    }
    return true;
}

#if defined(HAVE_TC_RAMCACHE) && !defined(PLUGIN) && !defined(__PCTOOL__)
static bool allocate_tagcache(void);

/* the database's memory let go, as it is unloaded */
static void free_ramcache(void)
{
    tc_stat.ramcache = false;
    ramcache_generation++;
    if (tcramcache.handle <= 0)
        return;
    const int handle = tcramcache.handle;
    tcramcache.hdr = NULL;
    tcramcache.handle = 0;
    tc_stat.ramcache_allocated = 0;
    ram_kinds_count = 0;
    music_names_room = 0;
    core_free(handle);
}
#endif

/* The old titles build_index() takes in, as it reads them: all but the
   blanked and those of the entries left out (compact_index()); every one of
   a file it can't read whole, whose build then fails anyway. old_count is
   the master's entries, commit_idx loaded. */
static long count_old_titles(long old_count)
{
    struct tagcache_header tch;
    const int fd = open_tag_fd(&tch, tag_title, false);
    if (fd < 0)
        return 0;
    long n = 0;
    tagr_start(fd);
    for (long i = 0; i < tch.entry_count; i++)
    {
        struct tagfile_entry entry;
        const enum e_read_errors rc =
            tagr_read_entry_and_tag(&entry, build_idx_buf, build_idx_bufsz);
        if (rc == e_SUCCESS_LEN_ZERO)
            continue;
        if (rc != e_SUCCESS)
        {
            n = tch.entry_count;
            break;
        }
#ifdef TAGCACHE_COMPACT
        if (entry.idx_id >= 0 && entry.idx_id < old_count
            && compact_index(entry.idx_id) < 0)
            continue;
#else
        (void)old_count;
#endif
        n++;
        do_timed_yield();
    }
    close(fd);
    return n;
}

#ifdef TAGCACHE_COMPACT
static long dead_now(struct master_header *mh);

/* the entries the scan's list of those it replaces names
   (TAGCACHE_FILE_REPLACED), deleted or not */
static long replaced_listed(void)
{
    const int fd = open_db_fd(TAGCACHE_FILE_REPLACED, O_RDONLY);
    if (fd < 0)
        return 0;
    int32_t magic;
    const off_t size = ffilesize(fd);
    const bool ok = read(fd, &magic, sizeof(magic)) == sizeof(magic)
                    && magic == TAGCACHE_MAGIC && size > (off_t)sizeof(magic);
    close(fd);
    return ok ? (long)((size - sizeof(magic)) / sizeof(struct replaced_entry))
              : 0;
}
#endif /* TAGCACHE_COMPACT */

#if !defined(PLUGIN) && !defined(__PCTOOL__)
/* All that a commit takes of the buffer at most: the master file with the
   new entries, the map of their new numbers, the Sort fields, and the
   largest of the tags' builds, which go one at a time. h is the scan's
   file's header, count the entries there are, kept those it keeps. */
static size_t commit_memory_need(const struct tagcache_header *h, long count,
                                 long kept)
{
    size_t tags = 0;
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (!TAGCACHE_IS_NUMERIC(tag))
            tags = MAX(tags, commit_tempbuf_need(tag, h, kept));
    }
    return (count + h->entry_count) * sizeof(struct index_entry)
           + compact_room(count) + sort_pairs_need() + tags + 2048;
}
#endif

static bool commit(void)
{
    struct tagcache_header tch;
    struct master_header   tcmh;
    int i, len, rc;
    int tmpfd;
    int masterfd;
    bool no_room;
#ifdef HAVE_DIRCACHE
    bool dircache_buffer_stolen = false;
#endif
#ifdef HAVE_TC_RAMCACHE
    bool ramcache_buffer_stolen = false;
#endif
    struct commit_journal journal;
    bool journal_written = false;
#if defined(HAVE_TC_RAMCACHE) && !defined(PLUGIN) && !defined(__PCTOOL__)
    bool reload = false; /* the database loaded again after the commit */
#endif
    logf("committing tagcache");

    while (write_lock)
        sleep(1);

    /* one that failed to put its files in place would leave them mixed */
    commit_recover();

#if !defined(PLUGIN)
    int fd = open_db_fd(TAGCACHE_FILE_NOCOMMIT, O_RDONLY);
    if (fd >= 0)
    {
        logf("canceling commit");
        tc_stat.commit_delayed = true;
        close(fd);
        tmpfd = -1;
    }
    else
#endif /*!defined(PLUGIN)*/
    {
        tmpfd = open_db_fd(TAGCACHE_FILE_TEMP, O_RDONLY);
    }
    if (tmpfd < 0)
    {
        logf("nothing to commit");
        return true;
    }


    /* Load the header. */
    len = sizeof(struct tagcache_header);
    rc = read(tmpfd, &tch, len);
    /* A scan's checkpoint (scan_checkpoint()) leaves more after the entries
       its header counts, which are passed over; one that says it holds more
       than it does is thrown away */
    const off_t tmpsize = ffilesize(tmpfd);

    if (tch.magic != TAGCACHE_MAGIC || rc != len || tch.entry_count < 0
        || tch.datasize < 0 || tmpsize < 0
        || (uint64_t)tmpsize < sizeof(tch) + (uint64_t)tch.datasize
               + (uint64_t)tch.entry_count * sizeof(struct temp_file_entry))
    {
        logf("incorrect tmpheader");
        close(tmpfd);
        remove_scan_files();
        return false;
    }
    if (!temp_file_whole(tmpfd, &tch, tmpsize))
    {
        /* made again by the next scan; the entries it would replace and
           their statistics are as they were */
        logf("damaged tmpfile");
        health_note("library commit: the scan's file damaged, of %ld entries:"
                    " dropped, for the next scan to make again",
                    (long)tch.entry_count);
        close(tmpfd);
        remove_scan_files();
        return false;
    }
#if defined(PLUGIN)
    /* the old entries of those it adds again go by the firmware's commit
       alone (commit_replaced()): it is left for that, at the next boot */
    const int replaced_fd = open_db_fd(TAGCACHE_FILE_REPLACED, O_RDONLY);
    if (replaced_fd >= 0)
    {
        logf("left to the firmware: entries to replace");
        close(replaced_fd);
        close(tmpfd);
        return false;
    }
#endif

    if (tch.entry_count == 0 && !commit_resorting)
    {
        /* A scan that found nothing new. Writing every tag file again the
           same way took as long as a commit of new files. */
        masterfd = open_master_fd(&tcmh, false);
        if (masterfd >= 0)
        {
            logf("nothing to commit");
            close(masterfd);
            close(tmpfd);
            remove_scan_files();
            return true;
        }
    }

    if (!commit_room(tmpfd, tch.entry_count))
    {
        close(tmpfd);
        remove_scan_files();
        return false;
    }

    /* Fully initialize existing headers (if any) before going further. */
    tc_stat.ready = check_all_headers();

#ifdef HAVE_EEPROM_SETTINGS
    remove_db_file(TAGCACHE_STATEFILE);
#endif
#ifdef TAGCACHE_SORT_FIELDS
    /* by the menu language and Use Sort Fields as they are now */
    commit_first = language_first();
    commit_sort_fields = sort_fields_wanted();
#endif

    /* At first be sure to unload the ramcache! Not under a search or a hold
       (tagcache_hold()) taken since the wait above, as during the file
       reads after it: it's waited for again, with no yield between the wait
       and the unload, and one taken after sees the database off memory */
#ifdef HAVE_TC_RAMCACHE
    while (write_lock)
        sleep(1);
    tc_stat.ramcache = false;
#ifndef __PCTOOL__
    free_ram_names();
#endif
#endif

    rc = false;
    commit_no_memory = false;
    commit_memory_drop = false;

    /* the entries there are, before anything is taken for them */
    memset(&journal, 0, sizeof(journal));
    long count = 0;
    {
        struct master_header mh;
        int fd = open_master_fd(&mh, false);
        if (fd >= 0)
        {
            count = mh.tch.entry_count;
            close(fd);
        }
        else
            journal.fresh = true;
    }
#ifdef TAGCACHE_COMPACT
    /* Under Updating Library, or before the menu: no list holds an entry's
       number then, which the commit changes */
    const bool drop = !journal.fresh && count > 0
        && (import_phase != TAGCACHE_IMPORT_NONE || !tc_stat.initialized);
#endif
    /* the old entries it keeps, as far as it knows before it deletes any:
       those deleted and those the scan replaces left out. A list of entries
       deleted already, by a cut commit done again, counts them twice: the
       tags are checked again with the count of the entries left out. */
    long kept = count;
#ifdef TAGCACHE_COMPACT
    if (drop)
    {
        struct master_header dead_mh;
        kept -= MIN(count, MAX(dead_now(&dead_mh), 0L) + replaced_listed());
    }
#endif

    /* Try to steal every buffer we can :) Before read_lock: taking the audio
       buffer's stops the music, whose track's end counts its play, which waits
       for read_lock to be let go, and the two waited on each other for good */
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    /* Free memory first, then the database's in memory, loaded again after
       every commit anyway, then the dircache's, whose build after is a walk
       over the whole disk: each only while the commit lacks what it takes,
       and not while music plays, whose audio buffer has the memory: the
       dircache then only if there is none, as before. */
    const size_t need = commit_memory_need(&tch, count, kept);
    const bool tempbuf_taken = tempbuf_size == 0;
    const bool playing = audio_status() & AUDIO_STATUS_PLAY;
    if (tempbuf_taken)
        allocate_tempbuf();
#ifdef HAVE_TC_RAMCACHE
    const bool had_ramcache = tc_stat.ramcache_allocated > 0;
    bool ramcache_freed = false;
    if (tempbuf_size < need && tcramcache.handle > 0 && !playing)
    {
        free_tempbuf();
        free_ramcache();
        ramcache_freed = true;
        allocate_tempbuf();
    }
#endif
#ifdef HAVE_DIRCACHE
    if (tempbuf_size < need && (!playing || tempbuf_size == 0))
    {
        free_tempbuf();
        dircache_free_buffer();
        dircache_buffer_stolen = true;
        allocate_tempbuf();
    }
#endif
    if (tempbuf_size < need)
        health_note("library commit: %lu KB of %lu KB to be had, %ld entries"
                    " and %ld new", (unsigned long)(tempbuf_size / 1024),
                    (unsigned long)(need / 1024), count,
                    (long)tch.entry_count);
#else /* PLUGIN || __PCTOOL__ */
#ifdef HAVE_DIRCACHE
    if (tempbuf_size == 0)
    {
        /* Suspend dircache to free its allocation. */
        dircache_free_buffer();
        dircache_buffer_stolen = true;

        allocate_tempbuf();
    }
#endif /* HAVE_DIRCACHE */

#ifdef HAVE_TC_RAMCACHE
    if (tempbuf_size == 0 && tc_stat.ramcache_allocated > 0)
    {
        tcrc_buffer_lock();
        tempbuf = (char *)(tcramcache.hdr + 1);
        tempbuf_size = tc_stat.ramcache_allocated - sizeof(struct ramcache_header) - 128
                       - ram_kinds_count - music_names_room;
        tempbuf_size &= ~0x03;
        ramcache_buffer_stolen = true;
    }
#endif /* HAVE_TC_RAMCACHE */

#if defined(PLUGIN)
    if (tempbuf_size == 0)
    {
        tempbuf = rb->plugin_get_audio_buffer(&tempbuf_size);
        tempbuf_size &= ~0x03;
    }
#endif /*defined(PLUGIN)*/
#endif /* PLUGIN || __PCTOOL__ */

    /* Beyond here, jump to commit_error to undo locks and restore dircache */
    read_lock++;
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    /* What's queued goes into the master before anything of it changes, as
       the deletions of commit_replaced(), and before it is read: from here to
       the swap the storage thread's flush leaves the queue alone (read_lock),
       and one it began before then is waited for. Not if the headers were
       found wanting: refused, each was lost; queued, it waits for the swap. */
    if (tc_stat.ready)
    {
        mutex_lock(&command_queue_mutex);
        command_queue_write(false);
        mutex_unlock(&command_queue_mutex);
    }
#endif

    /* And finally fail if there are no buffers available, its file kept:
       inside update_and_reload() it's tried again at once; from Q_UPDATE,
       Q_REBUILD or autoupdate it waits for the next import, check or
       boot. */
    if (tempbuf_size == 0)
    {
        logf("delaying commit until next boot");
        tc_stat.commit_delayed = true;
        close(tmpfd);
        goto commit_error;
    }
    logf("commit %" PRId32 " entries...", tch.entry_count);

    journal.magic = TAGCACHE_MAGIC;
    journal.state = JOURNAL_BUILDING;

    /* Every tag must fit before the first is rewritten, next to the master
       file in memory */
    {
        size_t master_size = (count + tch.entry_count)
                             * sizeof(struct index_entry);
#ifdef TAGCACHE_COMPACT
        master_size += compact_room(count);
#endif
        if (master_size + 1024 > tempbuf_size)
        {
            logf("buffer too small for the master file, delaying commit");
            commit_put_off_for_memory("the master", count, tch.entry_count,
                                      tempbuf_size);
            close(tmpfd);
            goto commit_error;
        }
        commit_full_size = tempbuf_size;
        commit_idx = STORAGE_ALIGN_DOWN((struct index_entry *)(tempbuf
            + tempbuf_size - (count + tch.entry_count)
                             * sizeof(struct index_entry)));
        tempbuf_size = ((char *)commit_idx - tempbuf) & ~0x03;
#ifdef TAGCACHE_COMPACT
        /* and the map of the entries' new numbers below it */
        compact_carve(count, drop);
#endif
#ifdef TAGCACHE_SORT_FIELDS
        /* and the Sort fields below it, for every tag */
        if (!load_sort_pairs())
        {
            logf("buffer too small for the Sort fields, delaying commit");
            commit_put_off_for_memory("the Sort fields", count,
                                      tch.entry_count, commit_full_size);
            close(tmpfd);
            goto commit_error;
        }
#endif

        for (i = 0; i < TAG_COUNT; i++)
        {
            if (TAGCACHE_IS_NUMERIC(i)
                || commit_tempbuf_need(i, &tch, kept) <= (size_t)tempbuf_size)
                continue;
            logf("buffer too small for tag %d, delaying commit", i);
            commit_put_off_for_memory(tagcache_tag_to_str(i), count,
                                      tch.entry_count, commit_full_size);
            close(tmpfd);
            goto commit_error;
        }
    }

    /* The entries the new ones replace go now, the scan's file whole: had
       the scan deleted them, a cut before its header would have lost them */
#if !defined(PLUGIN)
    /* a database made anew has none of the entries it lists */
    if (!journal.fresh && !commit_replaced())
    {
        tc_stat.commit_delayed = true;
        close(tmpfd);
        goto commit_error;
    }
#endif

    /* The old database stays as it is until the new one is done: the
       journal first, as it is what undoes the rest */
    for (i = 0; i < TAG_COUNT; i++)
    {
        if (TAGCACHE_IS_NUMERIC(i) || TAGCACHE_IS_SORTED(i))
            continue;
        journal.size[i] = -1;
        int fd = open_pathfmt(build_idx_buf, build_idx_bufsz, O_RDONLY,
                              "%s/" TAGCACHE_FILE_INDEX, tc_stat.db_path, i);
        if (fd >= 0)
        {
            journal.size[i] = ffilesize(fd);
            if (read(fd, &journal.hdr[i], sizeof(journal.hdr[i]))
                != sizeof(journal.hdr[i]))
                journal.size[i] = -1;
            close(fd);
        }
    }
    journal_written = true;
    if (!write_journal(&journal))
    {
        close(tmpfd);
        goto commit_error;
    }

    update_master_header();
    if (!load_master(journal.fresh, count + tch.entry_count, &tch))
    {
        logf("master load failed");
        close(tmpfd);
        goto commit_error;
    }
#if !defined(PLUGIN)
    commit_replaced_mark(count);
#endif
#ifdef TAGCACHE_COMPACT
    compact_plan();
    /* the commit goes through with them kept rather than fail at the names
       after the other tags were built */
    const bool names_refused = compact.dropped && !compact_names_whole();
    if (names_refused)
    {
        health_note("library commit: %ld deleted entries kept, their names'"
                    " file not as the entries have it", compact.dropped);
        compact.bits = NULL;
        compact.dropped = 0;
    }
    const long kept_now = count - compact.dropped;
#else
    const long kept_now = count;
#endif
    /* Every tag checked again with the titles it takes in counted, before
       the first is rewritten: the check above took the entries listed as
       replaced for deleted, as some may not be */
    commit_titles = count_old_titles(count);
    for (i = 0; i < TAG_COUNT; i++)
    {
        if (TAGCACHE_IS_NUMERIC(i)
            || commit_tempbuf_need(i, &tch, kept_now) <= (size_t)tempbuf_size)
            continue;
        commit_put_off_for_memory(tagcache_tag_to_str(i), count,
                                  tch.entry_count, commit_full_size);
        close(tmpfd);
        goto commit_error;
    }

    /* Now create the index files. */
    tc_stat.commit_step = 0;
    tch.datasize = 0;
    tc_stat.commit_delayed = false;
#ifdef TAGCACHE_SORT_FIELDS
    /* Quick Scroll's letters are noted anew as they're written */
    initials_commit = -1;
#endif

    for (i = 0; i < TAG_COUNT && !USR_CANCEL; i++)
    {
        int ret;

        if (TAGCACHE_IS_NUMERIC(i))
            continue;

        tc_stat.commit_step++;
#ifdef TAGCACHE_SORT_FIELDS
        sort_build_tag = i;
#endif
        ret = build_index(i, &tch, tmpfd);
#ifdef TAGCACHE_SORT_FIELDS
        sort_build_tag = -1;
#endif
        if (ret <= 0)
        {
            close(tmpfd);
            logf("tagcache failed init");
            if (ret == 0)
                tc_stat.commit_delayed = true;

            tc_stat.commit_step = 0;
            goto commit_error;
        }
#if !defined(PLUGIN)
        commit_built++; /* the bar's step, once the tag's file is built */
#endif
        do_timed_yield();
    }

    if (!build_numeric_indices(&tch, tmpfd))
    {
        logf("Failure to commit numeric indices");
        close(tmpfd);
        tc_stat.commit_step = 0;
        goto commit_error;
    }

    close(tmpfd);
#ifdef TAGCACHE_COMPACT
    if (!USR_CANCEL)
        compact_entries(tch.entry_count);
#endif

    /* the steps stay counted until the files are swapped: the progress
       bar after a sync showed the master write and swap as 45% */
    if (!USR_CANCEL)
    {
        /* Update the master index headers. */
        tcmh = commit_mh;
        tcmh.tch.entry_count += tch.entry_count;
        tcmh.tch.datasize = sizeof(struct master_header)
            + sizeof(struct index_entry) * tcmh.tch.entry_count
            + tch.datasize;
        tcmh.dirty = false;
        tcmh.commitid++;

        bool master_written = write_master(&tcmh);
#ifdef TAGCACHE_SORT_FIELDS
        master_written = master_written && write_sort_files()
                         && write_order_mark(tcmh.commitid);
#endif
        tempbuf_size = commit_full_size;
        commit_idx = NULL;
        if (!master_written)
            goto commit_error;

        /* all written: from here on, a reboot finishes the commit */
        journal.state = JOURNAL_SWAPPING;
        if (!write_journal(&journal))
            goto commit_error;
        journal_written = false;
#ifdef TAGCACHE_COMPACT
        compact_hold_queue();
#endif
        bool moved;
        const bool swapped = commit_swap(&moved);
#ifdef TAGCACHE_COMPACT
        compact_after_swap(moved);
#endif
        if (!swapped)
            goto commit_error;
#ifdef TAGCACHE_COMPACT
        if (compact.dropped)
            health_note("library commit: %ld deleted entries of %ld left out,"
                        " %ld new", compact.dropped, compact.old,
                        (long)tch.entry_count);
        if (compact.bits)
            dead_entries = 0;
        compact_refused = names_refused ? tcmh.commitid : -1;
        dead_mark_write(tcmh.commitid, tcmh.tch.entry_count);
#endif
#ifdef TAGCACHE_SORT_FIELDS
        initials_commit = tcmh.commitid;
        /* the lists by the files as they're sorted now */
        sortkey_set_first(commit_first);
        db_sort_fields = commit_sort_fields;
#endif

        logf("tagcache committed");
        song_count = -1;
        tagcache_commit_finalize();

#if defined(HAVE_TC_RAMCACHE)
        if (ramcache_buffer_stolen)
        {
            tempbuf = NULL;
            tempbuf_size = 0;
            ramcache_buffer_stolen = false;
            tcrc_buffer_unlock();
        }

#if defined(PLUGIN) || defined(__PCTOOL__)
        /* Reload tagcache only if we committed new entries */
        if (tc_stat.ramcache_allocated > 0 && tch.entry_count > 0)
            tagcache_start_scan();
#else
        /* or after its memory is back, below */
        reload = had_ramcache && (tch.entry_count > 0 || compact.dropped);
#endif
#endif /* HAVE_TC_RAMCACHE */

#if !defined(PLUGIN)
        /* and its last: the numbers, the master, the swap */
        commit_built++;
#endif
        rc = true;
    } /*!USR_CANCEL*/

commit_error:
    /* by the free space, before the undo frees what was written: errno
       isn't the failed write's here */
    no_room = !rc && !room_for(1024);
    tc_stat.commit_step = 0;
#ifdef TAGCACHE_SORT_FIELDS
    sort_pairs = NULL; /* in the buffer */
    sort_pair_count = 0;
    sort_values_size = 0;
#endif
    if (commit_idx)
    {
        tempbuf_size = commit_full_size;
        commit_idx = NULL;
    }
    if (journal_written)
        commit_undo(&journal);
#ifdef TAGCACHE_SORT_FIELDS
    /* those of the database as it stayed */
    if (initials_commit < 0)
        initials_load();
#endif
#ifdef HAVE_TC_RAMCACHE
    if (ramcache_buffer_stolen)
    {
        tempbuf = NULL;
        tempbuf_size = 0;
        tcrc_buffer_unlock();
    }
#endif /* HAVE_TC_RAMCACHE */

    read_lock--;
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    /* what waited through the commit, at the disk's next idle */
    run_command_queue(false);
#endif

#ifdef TAGCACHE_COMPACT
    /* in the buffer */
    compact = (struct compact_map){ 0 };
#endif
    commit_titles = -1;
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    if (tempbuf_taken)
        free_tempbuf();
#endif
#ifdef HAVE_DIRCACHE
    /* Resume the dircache, if we stole the buffer. */
    if (dircache_buffer_stolen)
    {
        free_tempbuf();
        dircache_resume();
    }
#endif /* HAVE_DIRCACHE */
#if defined(HAVE_TC_RAMCACHE) && !defined(PLUGIN) && !defined(__PCTOOL__)
    /* its memory again, at the database's new size: after the buffer, the
       caller's too, which it only frees after the commit */
    if (ramcache_freed)
    {
        free_tempbuf();
        if (global_settings.tagcache_ram)
            allocate_tagcache();
    }
    if (reload && tc_stat.ramcache_allocated > 0)
        tagcache_start_scan();
#endif

    /* as a commit refused for room: not tried again at each boot without
       the message; and one without a database put off for memory */
    if (no_room || commit_memory_drop)
        remove_scan_files();
    return rc;
}

void tagcache_commit_finalize(void)
{
    tc_stat.ready = check_all_headers();
    tc_stat.readyvalid = true;
}

#if !defined(PLUGIN)
#ifndef __PCTOOL__

static bool modify_numeric_entry(int masterfd, int idx_id, int tag, long data)
{
    struct index_entry idx;

    if (!tc_stat.ready)
        return false;

    if (!TAGCACHE_IS_NUMERIC(tag))
        return false;

    if (!get_index(masterfd, idx_id, &idx, false))
        return false;

    idx.tag_seek[tag] = data;
    idx.flag |= FLAG_DIRTYNUM;

    return write_index(masterfd, idx_id, &idx);
}

#if 0
bool tagcache_modify_numeric_entry(struct tagcache_search *tcs,
                                   int tag, long data)
{
    struct master_header myhdr;

    if (tcs->masterfd < 0)
    {
        if ( (tcs->masterfd = open_master_fd(&myhdr, true)) < 0)
            return false;
    }

    return modify_numeric_entry(tcs->masterfd, tcs->idx_id, tag, data);
}
#endif

static bool command_queue_is_full(void)
{
    int next;

    next = command_queue_widx + 1;
    if (next >= TAGCACHE_COMMAND_QUEUE_LENGTH)
        next = 0;

    return (next == command_queue_ridx);
}

/* What's queued, into the master file (and the database in memory), with
   the queue's mutex held. keep: written and left queued as well, all of it
   values set, not added to, for a write again */
static void command_queue_write(bool keep)
{
    struct master_header myhdr;
    int masterfd;

    /* not to be had, as after a rebuild took the files: what's queued waits
       for the next try, and the queue stays free for playback to add to, which
       otherwise waited on it from then on */
#ifdef TAGCACHE_COMPACT
    /* kept queued: written after compact_after_swap() */
    if (compact.queue_held)
        return;
#endif
    if ( (masterfd = open_master_fd(&myhdr, true)) < 0)
        return;

    for (int ridx = command_queue_ridx; ridx != command_queue_widx; )
    {
        struct tagcache_command_entry *ce = &command_queue[ridx];

        switch (ce->command)
        {
            case CMD_UPDATE_MASTER_HEADER:
            {
                close(masterfd);
                update_master_header();

                /* Re-open the masterfd. */
                if ( (masterfd = open_master_fd(&myhdr, true)) < 0)
                    return;

                break;
            }
            case CMD_UPDATE_NUMERIC:
            {
                modify_numeric_entry(masterfd, ce->idx_id, ce->tag, ce->data);
                break;
            }
        }

        if (++ridx >= TAGCACHE_COMMAND_QUEUE_LENGTH)
            ridx = 0;
        if (!keep)
            command_queue_ridx = ridx;
    }

    close(masterfd);

    if (!keep)
        tc_stat.queue_length = 0;
}

/* the storage thread's, at the disk's idle */
static void command_queue_sync_callback(void)
{
    mutex_lock(&command_queue_mutex);
    /* Not inside a commit (read_lock): written to the old master, which the
       commit's new one replaces, the plays and ratings were lost. They wait
       for the database's thread to register this again after it; what was
       queued before it is in the master it read (commit()). */
    if (!read_lock)
        command_queue_write(false);
    mutex_unlock(&command_queue_mutex);
}

static void run_command_queue(bool force)
{
    if (COMMAND_QUEUE_IS_EMPTY)
        return;

    /* At once: on the database's thread, as at USB and with the queue full,
       never inside a commit; and from tree_flush() as USB connects, which
       may be inside one (read_lock). Then into the old master too, which a
       reset or power loss before the swap leaves in place (commit_recover()
       undoes the commit), and kept queued, for the new one after the swap.
       Sleep's flush takes the storage thread's way, which leaves a commit's
       queue alone; a power-off is refused during a commit's steps and waits
       for the rest of it, or with an empty battery flushes nothing. */
    if (force || command_queue_is_full())
    {
        mutex_lock(&command_queue_mutex);
        command_queue_write(read_lock > 0);
        mutex_unlock(&command_queue_mutex);
    }
    else
        register_storage_idle_func(command_queue_sync_callback);
}

/* With numbering, an entry's: false, nothing queued, once the entries are
   numbered anew, as while it waited for room */
static bool queue_command(int cmd, long idx_id, int tag, long data,
                          const long *numbering)
{
    while (1)
    {
        int next;

        mutex_lock(&command_queue_mutex);
        if (numbering && *numbering != entries_numbering)
        {
            mutex_unlock(&command_queue_mutex);
            return false;
        }
        next = command_queue_widx + 1;
        if (next >= TAGCACHE_COMMAND_QUEUE_LENGTH)
            next = 0;

        /* Make sure queue is not full. */
        if (next != command_queue_ridx)
        {
            struct tagcache_command_entry *ce = &command_queue[command_queue_widx];

            ce->command = cmd;
            ce->idx_id = idx_id;
            ce->tag = tag;
            ce->data = data;

            command_queue_widx = next;

            tc_stat.queue_length++;

            mutex_unlock(&command_queue_mutex);
            return true;
        }

        /* Queue is full, try again later... */
        mutex_unlock(&command_queue_mutex);
        sleep(1);
    }
}

long tagcache_increase_serial(void)
{
    long old;

    if (!tc_stat.ready)
        return -2;

    while (read_lock)
        sleep(1);

    old = current_tcmh.serial++;
    queue_command(CMD_UPDATE_MASTER_HEADER, 0, 0, 0, NULL);

    return old;
}

static long rating_generation, plays_generation;

/* for the entry as the entries were numbered then (entries_numbering) */
static bool update_numeric_in(int idx_id, int tag, long data, long numbering)
{
    if (tag == tag_rating)
        rating_generation++;
    else if (tag == tag_playcount || tag == tag_lastplayed)
        plays_generation++;
    if (tag == tag_playcount || tag == tag_lastelapsed)
        states_generation++;
    return queue_command(CMD_UPDATE_NUMERIC, idx_id, tag, data, &numbering);
}

void tagcache_update_numeric(int idx_id, int tag, long data)
{
    update_numeric_in(idx_id, tag, data, entries_numbering);
}

bool tagcache_update_track(struct mp3entry *id3, int tag, long data)
{
    /* its number read again after a wait that let the entries be numbered
       anew: the playback's id3s were then (audio_entries_renumber()) */
    while (id3->tagcache_idx > 0)
    {
        if (update_numeric_in(id3->tagcache_idx - 1, tag, data,
                              entries_numbering))
            return true;
    }
    return false;
}

long tagcache_numbering(void)
{
    return entries_numbering;
}

long tagcache_runtime_generation(bool ratings)
{
    return ratings ? rating_generation : plays_generation;
}

/* the entries, those removed too: as many as a pass over them can give */
int tagcache_entry_count(void)
{
    return current_tcmh.tch.entry_count;
}

/* The library's memory plan. What is free for the library's rooms and the
   music, with the music stopped, is given out in this order, each the
   library's only if what is left keeps LIBRARY_MUSIC_FLOOR:
     1. the playlist, a slot for each song (16 B on the iPod: its index and
        its dircache reference, which is also Shuffle Albums' and a mix's
        room), else its setting's;
     2. the database in memory, as it's allocated and loaded
        (ramcache_room()): its entries and tags, then its files' names and
        their paths, with 1. and the lists at their setting's left, and what
        the tables made from it keep (later_tables()); else the paths give
        way, from the dircache then, and the names after them, and only then
        does the database stay on the disk;
     3. the lists, a row for each song and Songs' names (songs_names_room()),
        else their setting's.
   A room goes below its setting only where even that would take the floor.
   The rooms are the settings' at boot (playlist_init(), tree_mem_init());
   the library's are planned once its database is in memory, near the end of
   Updating Library, before Songs is made, and again whenever the database
   changed since, never with music playing (root_menu.c), the playlist's
   tracks kept. The songs are the entries not removed, rounded up to 1000:
   the same library and memory plan the same rooms, which Songs' order file
   goes by. A room kept to the setting or under it is noted in health.log.

   What the library's rooms take, on the iPod (the simulator's entries are
   larger, of 64-bit pointers), at 65 B a song in Songs with 20 B titles:
     songs   playlist  lists
     13000   512 KB    1.2 MB (the settings')
     45000   736 KB    3.1 MB
     150000  2.4 MB    9.9 MB */
#if defined(HAVE_TC_RAMCACHE) \
    && (defined(IPOD_VIDEO) || defined(IPOD_COLOR) || defined(IPOD_6G)) \
    && !defined(__PCTOOL__) && !defined(PLUGIN)
#define LIBRARY_ROOMS
/* the playlist writer's places, 8 B a song, fit the 2 MB plugin buffer */
#define LIBRARY_ROWS_MAX    200000
#define LISTS_EXTRA_ROWS    64  /* past the songs: the rows at the top of Songs */
#define ROOMS_LEAST         1000
/* the music's least: the PCM buffer and its scratch, 1.4 MB, and 1.6 MB of
   the file ahead, 15 s of CD lossless */
#define LIBRARY_MUSIC_FLOOR (3 * 1024 * 1024)
/* What the tables made after the database's load keep allocated past
   Updating Library, of each song, album, picture and artist's name: the
   covers' songs (itunesdb.c songs_index) and on the Photo Finder's songs of
   a pane's picture (finder_index); the covers' albums (covers_index), the
   albums' years (album_years.c, 2 B more to 32,767 albums) and the lists'
   covers (list_covers.c); the covers' pictures (pictures_index), 26,000 at
   most; the artists' rows (artist_rows.c) of the artists' and the album
   artists' names. With the years' 6 KB and a margin, which the lists'
   library room may take before the paths' (ramcache_room()): the plan
   keeps the floor. */
#define LATER_SONG          16
#ifdef ITUNESDB_FINDER_LARGE
#define LATER_FINDER_SONG   32
#else
#define LATER_FINDER_SONG   0
#endif
#define LATER_ALBUM         (32 + 16 + 2)
#define LATER_ALBUM_SMALL   2
#define LATER_SMALL_ALBUMS  32767
#define LATER_PICTURE       16
#define LATER_PICTURES_MAX  26000
#define LATER_ARTIST        20
#define LATER_MARGIN        (256 * 1024)
#define LATER_FIXED         (6 * 1024 + LATER_MARGIN)
/* a slot's and a row's bytes before playlist_init() and tree_mem_init()
   give them */
#define ROOMS_SLOT_GUESS    16
#define ROOMS_ROW_GUESS     (2 * sizeof(void *) + 3 * sizeof(int))

/* the rooms as made, and the library and settings they were planned for */
static struct {
    size_t slot_bytes, row_bytes;
    size_t playlist, lists;
    int32_t commitid;   /* -1 until planned for a library */
    int set_p, set_l;
    bool ramcache;
} rooms = { .commitid = -1 };

static int library_rows(long songs)
{
    return songs > 0 ? MIN(ALIGN_UP(songs + 1000, 1000), LIBRARY_ROWS_MAX)
                     : 0;
}

/* a tag file's header, zero without it; the database's state as it was,
   unlike open_tag_fd() */
static void tag_header(int tag, struct tagcache_header *tch)
{
    char fname[MAX_PATH];
    const int fd = open_pathfmt(fname, sizeof(fname), O_RDONLY,
                                "%s/" TAGCACHE_FILE_INDEX, tc_stat.db_path, tag);
    const bool ok = fd >= 0
        && read_tagcache_header(fd, tch) == sizeof(struct tagcache_header)
        && tch->magic == TAGCACHE_MAGIC;
    if (fd >= 0)
        close(fd);
    if (!ok)
        memset(tch, 0, sizeof(*tch));
}

/* the albums the database's songs make, by name and album artist: at most
   twice the album file's names, and no more than the songs */
static long library_albums(long songs)
{
    struct tagcache_header albums;
    tag_header(tag_album, &albums);
    return MIN((long)MAX(albums.entry_count, 0) * 2, MAX(songs, 0));
}

/* n of a table made for then songs, for as many more as there are now */
static size_t later_scaled(uint32_t n, size_t songs, uint32_t then)
{
    return (size_t)((uint64_t)n * MAX(songs, (size_t)then) / then);
}

/* The albums, the songs with a cover or a reason and their pictures as their
   tables' files last counted them; before those files are made (a first
   boot, an older firmware's), the bounds, until the load after an Updating
   Library that made them */
static size_t later_tables(long entries)
{
    struct tagcache_header artists, album_artists;
    tag_header(tag_artist, &artists);
    tag_header(tag_albumartist, &album_artists);
    const size_t songs = MAX(entries, 0);
    size_t albums = library_albums(entries);
    int32_t then = 0;
    const int kept = album_years_saved_count(&then);
    if (kept >= 0)
        albums = MIN(albums, later_scaled(kept, songs, then));
    size_t shown = songs;
    size_t pictures = MIN(songs, LATER_PICTURES_MAX);
#ifdef ITUNESDB_HAVE_ART
    uint32_t made, made_shown, made_pictures;
    if (itunesdb_covers_counts(&made, &made_shown, &made_pictures))
    {
        shown = MIN(shown, later_scaled(made_shown, songs, made));
        pictures = MIN(pictures, later_scaled(made_pictures, songs, made));
    }
#endif
    const size_t names = (size_t)MAX(artists.entry_count, 0)
                         + MAX(album_artists.entry_count, 0);
    return songs * LATER_FINDER_SONG + shown * LATER_SONG
           + albums * (LATER_ALBUM + (albums <= LATER_SMALL_ALBUMS
                                      ? LATER_ALBUM_SMALL : 0))
           + pictures * LATER_PICTURE + names * LATER_ARTIST + LATER_FIXED;
}

/* What those tables hold now, made from the database before: each one made
   again lets its room go first */
static size_t later_held(void)
{
    size_t bytes = album_years_bytes() + list_covers_index_bytes()
                   + artist_rows_bytes();
#ifdef ITUNESDB_HAVE_ART
    bytes += itunesdb_covers_bytes();
#endif
    return bytes;
}

/* the database's files' names' room for its entries, as ram_names_alloc()
   takes it, and that with their paths, of ram_paths_needed()'s size */
static size_t ram_table_room(long entries)
{
    return (size_t)MAX(entries, 0) * sizeof(struct path_name);
}

static size_t ram_names_room(long entries)
{
    struct tagcache_header paths;
    tag_header(tag_filename, &paths);
    return ram_table_room(entries) + (size_t)MAX(entries, 0) * sizeof(uint32_t)
           + (size_t)MAX(paths.datasize, 0);
}

/* The songs, the entries removed aside, and the bytes their titles take as
   Songs' names: from the database in memory, a title of none 64 for its
   file's name; else the songs counted on the disk, or every entry, and the
   title file's data for as many */
static void library_live(long *songs, size_t *titles)
{
    const long entries = current_tcmh.tch.entry_count;
    struct tagcache_header h;
    tag_header(tag_title, &h);
    const long counted = tagcache_get_song_count();
    *songs = counted >= 0 && counted <= entries ? counted : entries;
    /* the strings without their entries' heads, as the sum below has them */
    const long data = (long)h.datasize - (long)h.entry_count
                                         * (long)sizeof(struct tagfile_entry);
    *titles = entries > 0
        ? (size_t)((uint64_t)MAX(data, 0) * *songs / entries) : 0;
    if (!tc_stat.ramcache || !tcramcache.hdr->tags[tag_title])
        return;
    long n = 0;
    size_t bytes = 0;
    tcrc_buffer_lock();
    /* in memory the strings follow their file's header, which seeks count */
    const char *strings = tcramcache.hdr->tags[tag_title];
    const int32_t head = sizeof(struct tagcache_header);
    const int32_t end = head + ((const struct tagcache_header *)strings)->datasize
                        - (int32_t)sizeof(struct tagfile_entry);
    for (long i = 0; i < entries; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        if (idx->flag & FLAG_DELETED)
            continue;
        n++;
        const int32_t seek = idx->tag_seek[tag_title];
        if (seek < head || seek > end)
            continue;
        const struct tagfile_entry *ep =
            (const struct tagfile_entry *)&strings[seek];
        bytes += ep->tag_length > 0 && strcmp(ep->tag_data, UNTAGGED)
                 ? (size_t)MIN(ep->tag_length, end - seek) : 64;
    }
    tcrc_buffer_unlock();
    *songs = n;
    *titles = bytes;
}

/* Songs' names' room for rows: its titles, its sort (songs_sort_room():
   8 B a song of keys, the albums' 2 B each, then the rows' numbers twice,
   8 B a song, or the albums' places by date, 8 B each, whichever is more),
   and the bars over its albums, 16 B each (song_groups()), once they're
   made; the albums at most twice the album file's names, those of other
   album artists aside, and 64 KB to spare */
static size_t songs_names_room(int rows, size_t titles)
{
    const size_t n_albums = library_albums(rows);
    return titles + 8 * (size_t)rows
           + 2 * n_albums + MAX(8 * (size_t)rows, 8 * n_albums)
           + 16 * n_albums + 64 * 1024;
}

static size_t lists_row_bytes(void)
{
    return rooms.row_bytes ? rooms.row_bytes : ROOMS_ROW_GUESS;
}

static size_t lists_setting_bytes(int setting)
{
    return (size_t)setting * (lists_row_bytes() + AVERAGE_FILENAME_LENGTH);
}

/* The lists' room for the library (3. above): its rows and Songs' names;
   false for a library within the setting's rows, which the lists keep */
static bool lists_library(long songs, size_t titles, int *rows, size_t *names)
{
    const int set_l = global_settings.max_files_in_dir;
    const int library = library_rows(songs);
    *rows = library + LISTS_EXTRA_ROWS;
    if (library <= 0 || *rows <= set_l)
        return false;
    *names = MAX(songs_names_room(*rows, titles),
                 (size_t)set_l * AVERAGE_FILENAME_LENGTH);
    return true;
}

/* what that room takes past the setting's */
static size_t lists_library_more(void)
{
    long songs = 0;
    size_t titles = 0;
    if (tc_stat.ready)
        library_live(&songs, &titles);
    int rows;
    size_t names;
    if (!lists_library(songs, titles, &rows, &names))
        return 0;
    const size_t bytes = (size_t)rows * lists_row_bytes() + names;
    const size_t set = lists_setting_bytes(global_settings.max_files_in_dir);
    return bytes > set ? bytes - set : 0;
}

/* What the database's memory must leave of what is free: the playlist's
   growth to a slot for each of its entries, the lists' to their setting's,
   what the tables made from it will take past what they hold now and the
   music's floor */
static size_t ramcache_leaves(long entries)
{
    const int set_p = global_settings.max_files_in_playlist;
    const size_t slot = rooms.slot_bytes ? rooms.slot_bytes : ROOMS_SLOT_GUESS;
    const size_t playlist = (size_t)MAX(library_rows(entries), set_p) * slot;
    const size_t lists = lists_setting_bytes(global_settings.max_files_in_dir);
    const size_t later = later_tables(entries), held = later_held();
    return LIBRARY_MUSIC_FLOOR + (later > held ? later - held : 0)
           + (playlist > rooms.playlist ? playlist - rooms.playlist : 0)
           + (lists > rooms.lists ? lists - rooms.lists : 0);
}

/* What is free for the database's memory, with the music's buffer, the
   paths' and names' room held and the lists' past their setting's given
   back for it: the plan makes the lists again after the load, the floor
   kept. Never with music playing (-1) */
static long ramcache_free(void)
{
    if (audio_status() & AUDIO_STATUS_PLAY)
        return -1;
    size_t avail = core_available() + audio_buffer_held();
    if (ram_names_handle > 0)
        avail += ram_names_capacity * sizeof(struct path_name);
    if (ram_paths_handle > 0)
        avail += ram_paths_count * sizeof(uint32_t) + ram_paths_size;
    const size_t lists = lists_setting_bytes(global_settings.max_files_in_dir);
    if (rooms.lists > lists)
        avail += rooms.lists - lists;
    return (long)MIN(avail, (size_t)LONG_MAX);
}
#endif /* LIBRARY_ROOMS */

/* At boot, the settings' rooms, of entry_bytes a slot or a row */
int tagcache_playlist_room(int setting, size_t entry_bytes)
{
#ifdef LIBRARY_ROOMS
    rooms.slot_bytes = entry_bytes;
    rooms.playlist = (size_t)setting * entry_bytes;
#else
    (void)entry_bytes;
#endif
    return setting;
}

void tagcache_lists_room(int setting, size_t entry_bytes, int *rows,
                         int *names_size)
{
    *rows = setting;
    *names_size = setting * AVERAGE_FILENAME_LENGTH;
#ifdef LIBRARY_ROOMS
    rooms.row_bytes = entry_bytes;
    rooms.lists = lists_setting_bytes(setting);
#else
    (void)entry_bytes;
#endif
}

void tagcache_rooms_plan(size_t held, struct library_rooms *plan)
{
    const int set_p = global_settings.max_files_in_playlist;
    const int set_l = global_settings.max_files_in_dir;
    plan->playlist = set_p;
    plan->list_rows = set_l;
    plan->list_names = set_l * AVERAGE_FILENAME_LENGTH;
#ifdef LIBRARY_ROOMS
    const size_t slot = rooms.slot_bytes, row = rooms.row_bytes;
    const size_t avail = core_available() + held;
    const size_t floor = LIBRARY_MUSIC_FLOOR;
    long songs = 0;
    size_t titles = 0;
    if (tc_stat.ready)
        library_live(&songs, &titles);
    const int library = library_rows(songs);
    const size_t lists_set = lists_setting_bytes(set_l);

    /* 1. the playlist, the lists at their setting's beside it */
    const size_t p_avail = avail > lists_set + floor
                           ? avail - lists_set - floor : 0;
    if (library > set_p && (size_t)library * slot <= p_avail)
        plan->playlist = library;
    else
    {
        if (library > set_p)
            health_note("library: the playlist kept to the setting, for want"
                        " of %lu KB of %lu KB free",
                        (unsigned long)((library * slot - MIN(library * slot,
                                                              p_avail)) / 1024),
                        (unsigned long)(avail / 1024));
        if ((size_t)set_p * slot > p_avail)
        {
            plan->playlist = MAX((int)(p_avail / slot), ROOMS_LEAST);
            health_note("library: the playlist kept to %d of the setting's %d,"
                        " the music's floor kept", plan->playlist, set_p);
        }
    }
    const size_t taken = (size_t)plan->playlist * slot;

    /* 3. the lists, the database's memory taken already */
    int r;
    size_t names;
    if (lists_library(songs, titles, &r, &names))
    {
        const size_t need = taken + (size_t)r * row + names + floor;
        if (avail >= need)
        {
            plan->list_rows = r;
            plan->list_names = names;
        }
        else
            health_note("library: the lists kept to the setting, for want of"
                        " %lu KB of %lu KB free",
                        (unsigned long)((need - avail) / 1024),
                        (unsigned long)(avail / 1024));
    }
    if (plan->list_rows == set_l && avail < taken + lists_set + floor)
    {
        const size_t room = avail > taken + floor ? avail - taken - floor : 0;
        plan->list_rows = MAX((int)(room / (row + AVERAGE_FILENAME_LENGTH)),
                              ROOMS_LEAST);
        plan->list_names = plan->list_rows * AVERAGE_FILENAME_LENGTH;
        health_note("library: the lists kept to %d rows of the setting's %d,"
                    " the music's floor kept", plan->list_rows, set_l);
    }
#else
    (void)held;
#endif
}

void tagcache_rooms_made(size_t playlist, size_t lists)
{
#ifdef LIBRARY_ROOMS
    rooms.playlist = playlist;
    rooms.lists = lists;
    rooms.commitid = tc_stat.ready ? current_tcmh.commitid : -1;
    rooms.set_p = global_settings.max_files_in_playlist;
    rooms.set_l = global_settings.max_files_in_dir;
    rooms.ramcache = tc_stat.ramcache;
#else
    (void)playlist;
    (void)lists;
#endif
}

bool tagcache_rooms_due(void)
{
#ifdef LIBRARY_ROOMS
    return tc_stat.ready && tc_stat.commit_step <= 0
           && import_phase == TAGCACHE_IMPORT_NONE
           && (rooms.commitid != current_tcmh.commitid
               || rooms.set_p != global_settings.max_files_in_playlist
               || rooms.set_l != global_settings.max_files_in_dir
               || rooms.ramcache != tc_stat.ramcache);
#else
    return false;
#endif
}

/* whether files are found in memory by their paths, all of them */
bool tagcache_finds_entries(void)
{
#ifdef HAVE_TC_RAMCACHE
    return tc_stat.ready && tc_stat.ramcache && ram_names_handle > 0;
#else
    return false;
#endif
}

/* the entry of a file by its path's hash, from memory, or -1 */
long tagcache_entry_of_hash(uint64_t hash)
{
#ifdef HAVE_TC_RAMCACHE
    if (tagcache_finds_entries())
    {
        const long idx_id = find_path_hash(ram_names_handle, ram_names_count,
                                           hash, NULL);
        if (idx_id >= 0 && idx_id < current_tcmh.tch.entry_count
            && !(tcramcache.hdr->indices[idx_id].flag & FLAG_DELETED))
            return idx_id;
    }
#endif
    (void)hash;
    return -1;
}

/* the entry of a file, from memory, or -1: by its path's hash, its path's
   not taken without the names there */
long tagcache_find_entry(const char *filename)
{
#ifdef HAVE_TC_RAMCACHE
    if (tagcache_finds_entries())
        return tagcache_entry_of_hash(itunesdb_path_hash(filename));
#endif
    (void)filename;
    return -1;
}

static void entry_numbers(int idx_id, const struct index_entry *idx,
                          struct tagcache_numbers *n)
{
    n->length = tc_find_tag(tag_length, idx_id, idx);
    n->playcount = tc_find_tag(tag_playcount, idx_id, idx);
    n->playtime = tc_find_tag(tag_playtime, idx_id, idx);
    n->rating = tc_find_tag(tag_rating, idx_id, idx);
    n->lastplayed = tc_find_tag(tag_lastplayed, idx_id, idx);
#if defined(HAVE_TC_RAMCACHE)
    n->kind = ram_kind(idx_id);
#else
    n->kind = 0;
#endif
}

/* a numeric tag's value queued for an entry, the newest, else its own */
static long queued_or(int tag, int idx_id, const struct index_entry *idx)
{
    for (int ridx = command_queue_widx; ridx != command_queue_ridx; )
    {
        if (--ridx < 0)
            ridx = TAGCACHE_COMMAND_QUEUE_LENGTH - 1;
        if (command_queue[ridx].command == CMD_UPDATE_NUMERIC
            && command_queue[ridx].idx_id == idx_id
            && command_queue[ridx].tag == tag)
            return command_queue[ridx].data;
    }
    return idx->tag_seek[tag];
}

/* One entry's numbers as they are now, the changes queued for it too: from
   memory only, as a skin asks each frame. Without the queue's lock, which the
   storage thread holds over the disk's writes as it empties the queue: Now
   Playing waited on it. Nothing here yields, and an entry written there has
   its memory changed before it leaves the queue, so it's one or the other. */
bool tagcache_get_numbers(int idx_id, struct tagcache_numbers *n)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count)
        return false;
    const struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    if (idx->flag & FLAG_DELETED)
        return false;
    n->length = queued_or(tag_length, idx_id, idx);
    n->playcount = queued_or(tag_playcount, idx_id, idx);
    n->playtime = queued_or(tag_playtime, idx_id, idx);
    n->rating = queued_or(tag_rating, idx_id, idx);
    n->lastplayed = queued_or(tag_lastplayed, idx_id, idx);
    n->kind = ram_kind(idx_id);
    return true;
#else
    (void)idx_id;
    (void)n;
    return false;
#endif
}

#ifdef HAVE_TC_RAMCACHE
/* the entry in memory, NULL without it */
static const struct index_entry *ram_entry(int idx_id)
{
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count)
        return NULL;
    const struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    return idx->flag & FLAG_DELETED ? NULL : idx;
}
#endif

bool tagcache_get_string(int idx_id, int tag, char *buf, size_t size)
{
#ifdef HAVE_TC_RAMCACHE
    const struct index_entry *idx = ram_entry(idx_id);
    if (!idx || !size || tag < 0 || tag >= TAG_COUNT
        || TAGCACHE_IS_NUMERIC(tag) || !tcramcache.hdr->tags[tag])
        return false;
    const char *s = get_tag_string(idx, tag);
    if (!s)
        return false;
    strmemccpy(buf, s, size);
    return true;
#else
    (void)idx_id; (void)tag; (void)buf; (void)size;
    return false;
#endif
}

long tagcache_get_numeric_ram(int idx_id, int tag)
{
#ifdef HAVE_TC_RAMCACHE
    const struct index_entry *idx = ram_entry(idx_id);
    if (!idx || tag < 0 || tag >= TAG_COUNT || !TAGCACHE_IS_NUMERIC(tag))
        return -1;
    return idx->tag_seek[tag];
#else
    (void)idx_id; (void)tag;
    return -1;
#endif
}

int tagcache_track_kind(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    return tc_stat.ready ? ram_kind(idx_id) : 0;
#else
    (void)idx_id;
    return 0;
#endif
}

bool tagcache_track_compilation(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    return tc_stat.ready && ram_compilation(idx_id);
#else
    (void)idx_id;
    return false;
#endif
}

bool tagcache_track_merged(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    return tc_stat.ready && ram_compilation(idx_id) == 2;
#else
    (void)idx_id;
    return false;
#endif
}

bool tagcache_song_compilation(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    const uint8_t *kind = tc_stat.ready ? ram_kinds_byte(idx_id) : NULL;
    return kind && (*kind & RAM_KIND_COMPILATION);
#else
    (void)idx_id;
    return false;
#endif
}

bool tagcache_song_albumartist(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    const uint8_t *kind = tc_stat.ready ? ram_kinds_byte(idx_id) : NULL;
    return kind && (*kind & (RAM_KIND_COMPILATION | RAM_KIND_MARKED
                             | RAM_KIND_ALBUMARTIST))
                   == (RAM_KIND_COMPILATION | RAM_KIND_ALBUMARTIST);
#else
    (void)idx_id;
    return false;
#endif
}

bool tagcache_track_explicit(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count)
        return false;
    return (tcramcache.hdr->indices[idx_id].flag
            & (FLAG_EXPLICIT | FLAG_DELETED)) == FLAG_EXPLICIT;
#else
    (void)idx_id;
    return false;
#endif
}

bool tagcache_id3_explicit(const struct mp3entry *id3)
{
    if (!id3)
        return false;
#ifdef HAVE_TC_RAMCACHE
    if (id3->tagcache_idx > 0 && tc_stat.ready && tc_stat.ramcache)
        return tagcache_track_explicit(id3->tagcache_idx - 1);
#endif
    return id3->advisory == ID3_ADVISORY_EXPLICIT;
}

bool tagcache_kinds_known(void)
{
#ifdef HAVE_TC_RAMCACHE
    return tc_stat.ready && tc_stat.ramcache && ram_kinds_count > 0;
#else
    return false;
#endif
}

int tagcache_kind_if_known(int idx_id)
{
    return tagcache_kinds_known() ? tagcache_track_kind(idx_id) : -1;
}

int tagcache_path_kind(const char *path)
{
    return tagcache_track_kind(tagcache_find_entry(path));
}

int tagcache_id3_kind(const struct mp3entry *id3)
{
    return id3->tagcache_idx > 0 ? tagcache_track_kind(id3->tagcache_idx - 1)
                                 : tagcache_path_kind(id3->path);
}

bool tagcache_track_marked(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    const uint8_t *kind = tc_stat.ready ? ram_kinds_byte(idx_id) : NULL;
    return kind && (*kind & RAM_KIND_MARKED);
#else
    (void)idx_id;
    return false;
#endif
}

void tagcache_book_one_place(int idx_id, int playing)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count)
        return;
    const int32_t album = tcramcache.hdr->indices[idx_id].tag_seek[tag_album];
    const long numbering = entries_numbering;
    for (int i = 0; i < current_tcmh.tch.entry_count; i++)
    {
        /* the memory's place again at each: a queued change may wait, and
           a commit meanwhile unload it, or number the entries anew */
        if (!tc_stat.ramcache || !tcramcache.hdr
            || numbering != entries_numbering)
            break;
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        if (i == idx_id || i == playing || idx->tag_seek[tag_album] != album
            || (idx->flag & FLAG_DELETED) || ram_kind(i) != 2)
            continue;
        const bool place = queued_or(tag_lastelapsed, i, idx) > 0;
        const bool offset = queued_or(tag_lastoffset, i, idx) > 0;
        if (place)
            update_numeric_in(i, tag_lastelapsed, 0, numbering);
        if (offset)
            update_numeric_in(i, tag_lastoffset, 0, numbering);
    }
#else
    (void)idx_id; (void)playing;
#endif
}

long tagcache_track_place(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count)
        return 0;
    const struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    return (idx->flag & FLAG_DELETED) ? 0 : queued_or(tag_lastelapsed, idx_id, idx);
#else
    (void)idx_id;
    return 0;
#endif
}

long tagcache_states_generation(void)
{
    return states_generation;
}

int tagcache_episode_state(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr || idx_id < 0
        || idx_id >= current_tcmh.tch.entry_count)
        return EPISODE_PLAYED;
    const struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    const uint8_t *kind = ram_kinds_byte(idx_id);
    if ((idx->flag & FLAG_DELETED) || !kind)
        return EPISODE_PLAYED;
    if (queued_or(tag_lastelapsed, idx_id, idx) > 0)
        return EPISODE_STARTED;
    /* Finder's by its mark; another by its plays, as it has no mark */
    if (*kind & RAM_KIND_MARKED)
        return (*kind & RAM_KIND_UNPLAYED) ? EPISODE_NEW : EPISODE_PLAYED;
    return queued_or(tag_playcount, idx_id, idx) > 0 ? EPISODE_PLAYED : EPISODE_NEW;
#else
    (void)idx_id;
    return EPISODE_PLAYED;
#endif
}

int tagcache_match_entry(const int32_t *tag_seek)
{
#ifdef HAVE_TC_RAMCACHE
    return ram_entry_id((const struct index_entry *)tag_seek);
#else
    (void)tag_seek;
    return -1;
#endif
}

bool tagcache_set_unplayed(int idx_id, const char *path, bool unplayed)
{
#ifdef HAVE_TC_RAMCACHE
    const uint8_t *marked = ram_kinds_byte(idx_id);
    const long numbering = entries_numbering;
    if (!marked || !(*marked & RAM_KIND_MARKED)
        || !itunesdb_set_unplayed(path, unplayed))
        return false;
    /* after the write, which yields: the memory may have moved, or been
       loaded again with the entries numbered anew; without it, its next
       load has the mark from iTunesDB */
    if (numbering != entries_numbering)
        idx_id = tagcache_find_entry(path);
    uint8_t *kind = ram_kinds_byte(idx_id);
    states_generation++;
    if (!kind)
        return true;
    if (unplayed)
        *kind |= RAM_KIND_UNPLAYED;
    else
        *kind &= ~RAM_KIND_UNPLAYED;
    return true;
#else
    (void)idx_id; (void)path; (void)unplayed;
    return false;
#endif
}

long tagcache_track_rating(const struct mp3entry *id3)
{
    struct tagcache_numbers n;
    return id3->tagcache_idx && tagcache_get_numbers(id3->tagcache_idx - 1, &n)
           ? n.rating : id3->rating;
}

long tagcache_track_playcount(const struct mp3entry *id3)
{
    struct tagcache_numbers n;
    return id3->tagcache_idx && tagcache_get_numbers(id3->tagcache_idx - 1, &n)
           ? n.playcount : id3->playcount;
}

/* An entry's tags in memory, each what tagcache_sort_key() gives for a
   number or a string of a sorted file, for a comparison of many of them:
   NULL where it would give them otherwise, as for an entry deleted, or
   without the database in memory */
const int32_t *tagcache_sort_keys(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache && idx_id >= 0 && idx_id < current_tcmh.tch.entry_count
        && !(tcramcache.hdr->indices[idx_id].flag & FLAG_DELETED))
        return tcramcache.hdr->indices[idx_id].tag_seek;
#endif
    (void)idx_id;
    return NULL;
}

/* What an entry sorts by for a tag, from the database in memory: a number's
   value, or for a string of a sorted file its place there, which goes as the
   alphabet. 0 without the memory; -1 for a string of an entry deleted since,
   which names nothing (tagcache_tag_string() refuses it) and goes before
   every name. */
long tagcache_sort_key(int idx_id, int tag)
{
#ifdef HAVE_TC_RAMCACHE
    /* as it is in memory, without the queue, which has only what playing
       changes: nothing waited for in the middle of a sort */
    if (tc_stat.ramcache && idx_id >= 0 && idx_id < current_tcmh.tch.entry_count
        && (TAGCACHE_IS_NUMERIC(tag) || TAGCACHE_IS_SORTED(tag)))
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
        /* a deleted entry's string places are sums of the strings now
           (delete_entry_in()), not places: one read there would leave the
           tag's file */
        if ((idx->flag & FLAG_DELETED) && !TAGCACHE_IS_NUMERIC(tag))
            return -1;
        return idx->tag_seek[tag];
    }
#endif
    (void)idx_id;
    (void)tag;
    return 0;
}

/* Each entry's file and what smart playlists go by, to read them only: from
   memory when the database is there, and its numbers as changed even if not
   yet written, as the queue has them */
bool tagcache_read_entries(void (*fn)(int idx_id, const char *filename,
                                      const struct tagcache_numbers *n,
                                      void *data),
                           void *data, bool names)
{
    struct tagcache_search tcs;
    struct master_header myhdr;
    struct index_entry idx;
    char buf[TAGCACHE_BUFSZ];

    if (!tagcache_search(&tcs, tag_filename))
        return false;
    const int masterfd = open_master_fd(&myhdr, false);
    if (masterfd < 0)
    {
        tagcache_search_finish(&tcs);
        return false;
    }
    for (int i = 0; i < myhdr.tch.entry_count; i++)
    {
        if (!get_index(masterfd, i, &idx, true) || (idx.flag & FLAG_DELETED)
            || (names && !tagcache_retrieve(&tcs, i, tag_filename, buf, sizeof(buf))))
            continue;
        struct tagcache_numbers n;
        entry_numbers(i, &idx, &n);
        fn(i, names ? buf : NULL, &n, data);
        /* now and then: music may play meanwhile, and Updating Library's
           screen turns */
        if (!(i & 63))
        {
            library_update_poll();
            yield();
        }
    }
    close(masterfd);
    tagcache_search_finish(&tcs);
    return true;
}
#endif /* !__PCTOOL__ */

static bool write_tag(int fd, const char *tagstr, const char *datastr)
{
    char buf[512];
    const int bufsz = sizeof(buf);
    int i;

    snprintf(buf, bufsz, "%s=\"", tagstr);

    for (i = strlen(buf); i < (long)sizeof(buf)-4; i++)
    {
        if (*datastr == '\0')
            break;

        if (*datastr == '"' || *datastr == '\\')
            buf[i++] = '\\';

        else if (*datastr == '\n')
        {
            buf[i++] = '\\';
            buf[i] = 'n';
            continue;
        }

        buf[i] = *(datastr++);
    }

    str_setlen(buf, bufsz - 1);
    strmemccpy(&buf[i], "\" ", (bufsz - i - 1));

    write(fd, buf, i + 2);

    return true;
}

#ifndef __PCTOOL__

static bool read_tag(char *dest, long size,
                     const char *src, const char *tagstr)
{
    int pos;
    char current_tag[32];

    while (*src != '\0')
    {
        /* Skip all whitespace */
        while (*src == ' ')
            src++;

        if (*src == '\0')
            break;

        pos = 0;
        /* Read in tag name */
        while (*src != '=' && *src != ' ')
        {
            current_tag[pos] = *src;
            src++;
            pos++;

            if (*src == '\0' || pos >= (int) sizeof(current_tag))
                return false;
        }

        str_setlen(current_tag, pos);

        /* Read in tag data */

        /* Find the start. */
        while (*src != '"' && *src != '\0')
            src++;

        if (*src == '\0' || *(++src) == '\0')
            return false;

        /* Read the data: at most size - 1 bytes, for its NUL; a backslash
           at the line's end ends it too, as stepping over it read past the
           line */
        for (pos = 0; pos < size - 1; pos++)
        {
            if (*src == '\0')
                break;

            if (*src == '\\')
            {
                src++;
                if (*src == '\0')
                    break;
                if (*src == 'n')
                    dest[pos] = '\n';
                else
                    dest[pos] = *src;

                src++;
                continue;
            }

            if (*src == '\0')
                break;

            if (*src == '"')
            {
                src++;
                break;
            }

            dest[pos] = *(src++);
        }

        str_setlen(dest, pos);

        if (!strcasecmp(tagstr, current_tag))
            return true;
    }

    return false;
}

static int parse_changelog_line(int line_n, char *buf, void *parameters)
{
    struct index_entry idx;
    char tag_data[TAGCACHE_BUFSZ];
    int idx_id;
    long masterfd = (long)(intptr_t)parameters;
    const int import_tags[] = { tag_playcount, tag_rating, tag_playtime,
                                tag_lastplayed, tag_commitid, tag_lastelapsed,
                                tag_lastoffset, tag_dateadded };
    int i;
    (void)line_n;

    if (*buf == '#')
        return 0;

    /* logf("%d/%s", line_n, buf); */
    if (!read_tag(tag_data, sizeof tag_data, buf, "filename"))
    {
        logf("%d/filename missing", line_n);
        logf("-> %s", buf);
        return 0;
    }

    idx_id = find_index(tag_data);
    if (idx_id < 0)
    {
        logf("%d/entry not found", line_n);
        return 0;
    }

    if (!get_index(masterfd, idx_id, &idx, false))
    {
        logf("%d/failed to retrieve index entry", line_n);
        return 0;
    }

    /* Stop if tag has already been modified. */
    if (idx.flag & FLAG_DIRTYNUM)
        return 0;

    logf("%d/import: %s", line_n, tag_data);

    idx.flag |= FLAG_DIRTYNUM;
    for (i = 0; i < (long)(sizeof(import_tags)/sizeof(import_tags[0])); i++)
    {
        int data;

        if (!read_tag(tag_data, sizeof tag_data, buf,
                      tagcache_tag_to_str(import_tags[i])))
        {
            continue;
        }

        data = atoi(tag_data);
        if (data < 0)
            continue;

        idx.tag_seek[import_tags[i]] = data;

        if (import_tags[i] == tag_lastplayed && data >= current_tcmh.serial)
            current_tcmh.serial = data + 1;
        else if (import_tags[i] == tag_commitid && data >= current_tcmh.commitid)
            current_tcmh.commitid = data + 1;
    }

    return write_index(masterfd, idx_id, &idx) ? 0 : -5;
}

bool tagcache_import_changelog(void)
{
    struct master_header myhdr;
    struct tagcache_header tch;
    int clfd;
    long masterfd;
    char buf[2048];
    const int bufsz = sizeof(buf);

    if (!tc_stat.ready)
        return false;

    while (read_lock)
        sleep(1);

    clfd = open_db_fd(TAGCACHE_FILE_CHANGELOG, O_RDONLY);
    if (clfd < 0)
    {
        logf("failure to open changelog");
        return false;
    }

    if ( (masterfd = open_master_fd(&myhdr, true)) < 0)
    {
        close(clfd);
        return false;
    }

    write_lock++;
#ifdef TAGCACHE_SORT_FIELDS
    const int32_t commitid = current_tcmh.commitid;
#endif

    filenametag_fd = open_tag_fd(&tch, tag_filename, false);

    fast_readline(clfd, buf, bufsz, (void *)(intptr_t)masterfd,
                  parse_changelog_line);

    close(clfd);
    close(masterfd);

    if (filenametag_fd >= 0)
    {
        close(filenametag_fd);
        filenametag_fd = -1;
    }

    write_lock--;

#ifdef TAGCACHE_SORT_FIELDS
    if (update_master_header() && current_tcmh.commitid != commitid)
        order_mark_follow(commitid);
#else
    update_master_header();
#endif

    return true;
}

#endif /* !__PCTOOL__ */

#ifndef __PCTOOL__
/* the runtime values into an entry: false when it had them */
static bool runtime_set(struct index_entry *idx,
                        const struct tagcache_runtime *rt)
{
    const long values[] = {
        rt->playcount, rt->rating, rt->lastplayed, rt->playtime, rt->commitid,
        rt->lastelapsed, rt->lastoffset, rt->dateadded, rt->date, rt->year
    };
    static const unsigned char tags[] = {
        tag_playcount, tag_rating, tag_lastplayed, tag_playtime, tag_commitid,
        tag_lastelapsed, tag_lastoffset, tag_dateadded, tag_date, tag_year
    };
    bool changed = false;
    for (unsigned i = 0; i < ARRAYLEN(tags); i++)
    {
        changed |= idx->tag_seek[tags[i]] != values[i];
        idx->tag_seek[tags[i]] = values[i];
    }
    return changed;
}

/* the last tagcache_update_runtime()'s entries: given to update(), written
   back changed, and removed */
static struct { long looked, set, removed; } runtime_counted;

void tagcache_update_runtime_counts(long *looked, long *set, long *removed)
{
    *looked = runtime_counted.looked;
    *set = runtime_counted.set;
    *removed = runtime_counted.removed;
}

/* Calls update() with the filename and runtime values of every entry, and
   writes them back if it returns more than 0 and they changed, or removes
   the entry if it returns less than 0. One pass, for
   imports too big to look each file up. False if an entry's counts couldn't
   be written, or it couldn't be removed: the import is then done again, rather
   than noted as done with the disk's old counts and ratings, or a song whose
   file is gone, back after a reboot. */
bool tagcache_update_runtime(int (*update)(const char *filename,
                                           struct tagcache_runtime *rt,
                                           void *data),
                             void *data)
{
    struct tagcache_search tcs;
    struct master_header myhdr;
    struct index_entry idx;
    char buf[TAGCACHE_BUFSZ];
    int masterfd;

    memset(&runtime_counted, 0, sizeof(runtime_counted));
    if (!tagcache_search(&tcs, tag_filename))
        return false;

    masterfd = open_master_fd(&myhdr, true);
    if (masterfd < 0)
    {
        tagcache_search_finish(&tcs);
        return false;
    }
    int fds[TAG_COUNT];
    for (int tag = 0; tag < TAG_COUNT; tag++)
        fds[tag] = -1;
    int deleted = 0;
    bool redated = false;
    bool failed = false;

    for (int i = 0; i < myhdr.tch.entry_count; i++)
    {
        if (import_phase == TAGCACHE_IMPORT_COUNTS)
            counts_bar(i, myhdr.tch.entry_count);
        /* From memory when the database is there, as it is for Play Counts
           on every connection to a computer. Only an entry that changes is
           read from the disk: the copy in memory has seeks of its own. */
        /* one that can't be read, or whose name can't, is left as it is, as
           one iTunesDB hasn't: failed for it, the import would be done at
           every boot, and Play Counts never written */
        if (!get_index(masterfd, i, &idx, true)
            || !tagcache_retrieve(&tcs, i, tag_filename, buf, sizeof(buf)))
            continue;

        struct tagcache_runtime rt = {
            idx.tag_seek[tag_playcount], idx.tag_seek[tag_rating],
            idx.tag_seek[tag_lastplayed], idx.tag_seek[tag_playtime],
            idx.tag_seek[tag_commitid], idx.tag_seek[tag_lastelapsed],
            idx.tag_seek[tag_lastoffset], idx.tag_seek[tag_dateadded],
            idx.tag_seek[tag_date], idx.tag_seek[tag_year]
        };
        const long dates[] = { rt.dateadded, rt.date, rt.year };
        int action = update(buf, &rt, data);
        runtime_counted.looked++;
        if (action < 0)
        {
            /* a file that is gone, like the files a sync replaced */
            if (delete_entry_in(i, masterfd, myhdr.tch.entry_count, fds,
                                true))
            {
                deleted++;
                runtime_counted.removed++;
#if !defined(__PCTOOL__) && !defined(PLUGIN)
                lp_gone_note(buf);
#endif
            }
            else
                failed = true;
        }
        else if (action > 0 && runtime_set(&idx, &rt))
        {
            /* the disk's copy, written back changed: one that can't be read
               leaves the counts unset, and the import to be done again */
            if (get_index(masterfd, i, &idx, false))
            {
                runtime_set(&idx, &rt);
                idx.flag |= FLAG_DIRTYNUM;
                const bool written = write_index(masterfd, i, &idx);
                failed |= !written;
                runtime_counted.set += written;
                redated |= rt.dateadded != dates[0] || rt.date != dates[1]
                           || rt.year != dates[2];
            }
            else
                failed = true;
        }
        do_timed_yield();
    }
    if (deleted > 0)
    {
#if !defined(__PCTOOL__) && !defined(PLUGIN)
        lp_gone_flush();
#endif
        sweep_unused_tags(masterfd, myhdr.tch.entry_count, fds);
    }
    /* what's made from the database goes by this, and is out of date: Cover Flow's
       albums and the prepared lists of songs; with a date changed, the albums'
       dates and the albums added last too */
    const bool changed = deleted > 0 || redated;
    if (changed)
        current_tcmh.commitid++;

    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (fds[tag] >= 0)
            close(fds[tag]);
    }
    failed |= close(masterfd) < 0;
    tagcache_search_finish(&tcs);
#ifdef TAGCACHE_SORT_FIELDS
    if (update_master_header() && changed)
        order_mark_follow(current_tcmh.commitid - 1);
#else
    update_master_header();
#endif
    return !failed;
}

bool tagcache_runtime_by_hash(void (*seen)(uint64_t hash,
                                           const struct tagcache_runtime *rt,
                                           void *data),
                              void *data)
{
#ifdef HAVE_TC_RAMCACHE
    /* every entry's path in memory, as tagcache_update_runtime() reads
       them, and the names whole and of the database as it is */
    if (!ram_paths_all() || ram_names_handle <= 0)
        return false;
    /* and the files that pass opens, which fail it as they would there */
    struct tagcache_search tcs;
    if (!tagcache_search(&tcs, tag_filename))
        return false;
    struct master_header myhdr;
    const int masterfd = open_master_fd(&myhdr, true);
    if (masterfd < 0)
    {
        tagcache_search_finish(&tcs);
        return false;
    }
    const struct path_name *names = core_get_data_pinned(ram_names_handle);
    bool distinct = true;
    for (long k = 1; k < ram_names_count && distinct; k++)
        distinct = names[k].hash != names[k - 1].hash;
    for (long k = 0; distinct && k < ram_names_count; k++)
    {
        const long i = names[k].idx_id;
        if (import_phase == TAGCACHE_IMPORT_COUNTS)
            counts_bar(k, ram_names_count);
        /* as get_index() takes it from memory */
        if (i < 0 || i >= myhdr.tch.entry_count
            || i >= current_tcmh.tch.entry_count
            || (tcramcache.hdr->indices[i].flag & FLAG_DELETED))
            continue;
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        const struct tagcache_runtime rt = {
            idx->tag_seek[tag_playcount], idx->tag_seek[tag_rating],
            idx->tag_seek[tag_lastplayed], idx->tag_seek[tag_playtime],
            idx->tag_seek[tag_commitid], idx->tag_seek[tag_lastelapsed],
            idx->tag_seek[tag_lastoffset], idx->tag_seek[tag_dateadded],
            idx->tag_seek[tag_date], idx->tag_seek[tag_year]
        };
        seen(names[k].hash, &rt, data);
        if ((k & 255) == 0)
            do_timed_yield();
    }
    core_put_data_pinned((void *)names);
    close(masterfd);
    tagcache_search_finish(&tcs);
    return distinct;
#else
    (void)seen;
    (void)data;
    return false;
#endif
}

#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__) && !defined(PLUGIN)
/* Not tagcache_search(): the boot's import after a sync runs this before the
   header check that sets ready (tagcache_commit_finalize()), the master's
   own check being enough here, on this thread, between commits. No hold is
   taken, as no commit can come but on this thread. */
bool tagcache_history_pass(bool (*want)(struct tagcache_history_entry *e,
                                        void *data),
                           void (*take)(struct tagcache_history_entry *e,
                                        void *data),
                           void *data, char *bufs, bool (*stop)(void))
{
    static const int tags[] = { tag_title, tag_artist, tag_album,
                                tag_albumartist, tag_genre };
    if (tc_stat.commit_step > 0)
        return false;
    struct master_header myhdr;
    const int masterfd = open_master_fd(&myhdr, false);
    if (masterfd < 0)
        return false;
    struct tagcache_search tcs;
    memset(&tcs, 0, sizeof(tcs));
    for (int tag = 0; tag < TAG_COUNT; tag++)
        tcs.idxfd[tag] = -1;
    tcs.masterfd = masterfd;
    tcs.type = tag_filename;
#ifdef HAVE_TC_RAMCACHE
    tcs.ramsearch = tc_stat.ramcache;
#endif
    char *strs[6];
    for (int k = 0; k < 6; k++)
        strs[k] = bufs + k * TAGCACHE_BUFSZ;
    bool whole = true;
    struct index_entry idx;
    for (long i = 0; i < myhdr.tch.entry_count; i++)
    {
        if ((i & 63) == 0)
        {
            do_timed_yield();
            if (stop && stop())
            {
                whole = false;
                break;
            }
        }
        /* a deleted one reads false, as one that can't be read */
        if (!get_index(masterfd, i, &idx, true)
            || !retrieve(&tcs, i, &idx, tag_filename, strs[0], TAGCACHE_BUFSZ))
            continue;
        struct tagcache_history_entry e;
        memset(&e, 0, sizeof(e));
        e.path = strs[0];
        e.hash = itunesdb_path_hash(strs[0]);
        e.length = idx.tag_seek[tag_length];
        e.year = idx.tag_seek[tag_year];
        e.playcount = idx.tag_seek[tag_playcount];
        e.dateadded = idx.tag_seek[tag_dateadded];
        e.lastplayed = idx.tag_seek[tag_lastplayed];
#ifdef HAVE_TC_RAMCACHE
        if (tc_stat.ramcache && i < current_tcmh.tch.entry_count)
            e.kind = ram_kind(i);
#endif
        if (!want(&e, data))
            continue;
        const char **out[5] = { &e.title, &e.artist, &e.album,
                                &e.albumartist, &e.genre };
        for (int k = 0; k < 5; k++)
        {
            char *s = strs[k + 1];
            if (!retrieve(&tcs, i, &idx, tags[k], s, TAGCACHE_BUFSZ)
                || !strcmp(s, UNTAGGED))
                *s = '\0';
            *out[k] = s;
        }
        take(&e, data);
    }
    for (int tag = 0; tag < TAG_COUNT; tag++)
        if (tcs.idxfd[tag] >= 0)
            close(tcs.idxfd[tag]);
    close(masterfd);
    return whole;
}

/* The database's entries and commit id, as its file says, and the bytes of
   the files of the strings a pass gives: read from the disk, not touching
   the state, so that the UI's thread may ask */
long tagcache_history_entries(int32_t *commitid, size_t *strings)
{
    struct master_header h;
    *commitid = 0;
    if (strings)
    {
        static const int tags[] = { tag_title, tag_artist, tag_album,
                                    tag_albumartist, tag_genre, tag_filename };
        *strings = 0;
        for (size_t i = 0; i < ARRAYLEN(tags); i++)
        {
            char fname[MAX_PATH];
            const int fd = open_pathfmt(fname, sizeof(fname), O_RDONLY,
                                        "%s/" TAGCACHE_FILE_INDEX,
                                        tc_stat.db_path, tags[i]);
            if (fd >= 0)
            {
                *strings += MAX(ffilesize(fd), 0);
                close(fd);
            }
        }
    }
    const int fd = open_db_fd(TAGCACHE_FILE_MASTER, O_RDONLY);
    if (fd < 0)
        return 0;
    const bool ok = read(fd, &h, sizeof(h)) == sizeof(h)
                    && h.tch.magic == TAGCACHE_MAGIC;
    close(fd);
    if (!ok)
        return 0;
    *commitid = h.commitid;
    return h.tch.entry_count;
}

long tagcache_history_live(long entries)
{
#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache && tcramcache.hdr
        && current_tcmh.tch.entry_count == entries)
    {
        long live = 0;
        tcrc_buffer_lock();
        for (long i = 0; i < entries; i++)
            live += !(tcramcache.hdr->indices[i].flag & FLAG_DELETED);
        tcrc_buffer_unlock();
        return live;
    }
#endif
    return entries;
}

bool tagcache_history_request(void)
{
    if (!tc_stat.initialized)
        return false;
    queue_post(&tagcache_queue, Q_HISTORY_BUILD, 0);
    return true;
}
#endif

void tagcache_raise_commitid(void)
{
    current_tcmh.commitid++;
#ifdef TAGCACHE_SORT_FIELDS
    if (update_master_header())
        order_mark_follow(current_tcmh.commitid - 1);
#else
    update_master_header();
#endif
}
#endif /* !__PCTOOL__ */

bool tagcache_create_changelog(struct tagcache_search *tcs)
{
    struct master_header myhdr;
    struct index_entry idx;
    char buf[TAGCACHE_BUFSZ];
    const int bufsz = sizeof(buf);
    char temp[32];
    int clfd;
    int i, j;

    if (!tc_stat.ready)
        return false;

    if (!tagcache_search(tcs, tag_filename))
        return false;

    /* Initialize the changelog */
    clfd = open_db_fd(TAGCACHE_FILE_CHANGELOG, O_WRONLY | O_CREAT | O_TRUNC);
    if (clfd < 0)
    {
        logf("failure to open changelog");
        tagcache_search_finish(tcs);
        return false;
    }

    if (tcs->masterfd < 0)
    {
        if ( (tcs->masterfd = open_master_fd(&myhdr, false)) < 0)
        {
            close(clfd);
            tagcache_search_finish(tcs);
            return false;
        }
    }
    else
    {
        lseek(tcs->masterfd, 0, SEEK_SET);
        read_master_header(tcs->masterfd, &myhdr);
    }

    write(clfd, "## Changelog version 1\n", 23);

    for (i = 0; i < myhdr.tch.entry_count; i++)
    {
        if (read_index_entries(tcs->masterfd, &idx, 1) != sizeof(struct index_entry))
        {
            logf("read error #9");
            tagcache_search_finish(tcs);
            close(clfd);
            return false;
        }

        /* Skip until the entry found has been modified. */
        if (! (idx.flag & FLAG_DIRTYNUM) )
            continue;

        /* Skip deleted entries too. */
        if (idx.flag & FLAG_DELETED)
            continue;

        /* Now retrieve all tags. */
        for (j = 0; j < TAG_COUNT; j++)
        {
            if (TAGCACHE_IS_NUMERIC(j))
            {
                itoa_buf(temp, sizeof temp, (int)idx.tag_seek[j]);
                write_tag(clfd, tagcache_tag_to_str(j), temp);
                continue;
            }

            tcs->type = j;
            tagcache_retrieve(tcs, i, tcs->type, buf, bufsz);
            write_tag(clfd, tagcache_tag_to_str(j), buf);
        }

        write(clfd, "\n", 1);
        do_timed_yield();
    }

    close(clfd);

    tagcache_search_finish(tcs);

    return true;
}

/* masterfd is the master file, open for writing, with count entries, and
   fds[] the tag files, opened as needed and left open for the next one:
   closing each after a write made a deletion take a tenth of a second.
   With sweep_after, the tags it leaves unused are deleted later by
   sweep_unused_tags(), for all the entries deleted at once. buf is the room
   its file's name is read into: build_idx_buf on the database's thread,
   whose scan and commit use it too; another thread's own room elsewhere. */
static bool delete_entry_with(long idx_id, int masterfd, long count, int *fds,
                              bool sweep_after, char *buf, long bufsz)
{
    int tag, i;
    struct index_entry idx, myidx;
    int in_use[TAG_COUNT];

    logf("delete_entry(): %ld", idx_id);

#ifdef HAVE_TC_RAMCACHE
    /* At first mark the entry removed from ram cache. */
    if (tc_stat.ramcache)
    {
        tcramcache.hdr->indices[idx_id].flag |= FLAG_DELETED;
        entries_changed();
    }
#endif

    lseek(masterfd, sizeof(struct master_header)
          + idx_id * sizeof(struct index_entry), SEEK_SET);
    if (read_index_entries(masterfd, &myidx, 1) != sizeof(struct index_entry))
    {
        logf("delete_entry(): read error");
        return false;
    }

    if (myidx.flag & FLAG_DELETED)
    {
        logf("delete_entry(): already deleted!");
        return false;
    }

    myidx.flag |= FLAG_DELETED;
    lseek(masterfd, -(off_t)sizeof(struct index_entry), SEEK_CUR);
    if (write_index_entries(masterfd, &myidx, 1) != sizeof(struct index_entry))
    {
        logf("delete_entry(): write_error #1");
        return false;
    }

    /* Now check which tags are no longer in use (if any): a look at every
       entry for each deleted one, which took a sync that replaced 9000 files
       many minutes; those are left to one sweep after */
    for (tag = 0; tag < TAG_COUNT; tag++)
        in_use[tag] = sweep_after;
#ifdef HAVE_TC_RAMCACHE
    /* its own, and the sweep from memory has no names to go by */
    if (sweep_after && tc_stat.ramcache)
        in_use[tag_filename] = 0;
#endif

    lseek(masterfd, sizeof(struct master_header), SEEK_SET);
    for (i = 0; i < count && !sweep_after; i++)
    {
        struct index_entry *idxp;

#ifdef HAVE_TC_RAMCACHE
        /* Use RAM DB if available for greater speed */
        if (tc_stat.ramcache)
            idxp = &tcramcache.hdr->indices[i];
        else
#endif
        {
            if (read_index_entries(masterfd, &idx, 1) != sizeof(struct index_entry))
            {
                logf("delete_entry(): read error #2");
                return false;
            }
            idxp = &idx;
        }

        if (idxp->flag & FLAG_DELETED)
            continue;

        for (tag = 0; tag < TAG_COUNT; tag++)
        {
            if (TAGCACHE_IS_NUMERIC(tag))
                continue;

            if (idxp->tag_seek[tag] == myidx.tag_seek[tag])
                in_use[tag]++;
        }
    }

    /* Now delete all tags no longer in use. */
    for (tag = 0; tag < TAG_COUNT; tag++)
    {
        struct tagcache_header tch;
        int oldseek = myidx.tag_seek[tag];

        if (TAGCACHE_IS_NUMERIC(tag))
            continue;

        /**
         * Replace tag seek with a hash value of the field string data.
         * That way runtime statistics of moved or altered files can be
         * resurrected.
         */
#ifdef HAVE_TC_RAMCACHE
        if (tc_stat.ramcache && tag != tag_filename)
        {
            struct tagfile_entry *tfe;
            int32_t *seek = &tcramcache.hdr->indices[idx_id].tag_seek[tag];

            /* crc_32 is assumed not to yield (why would it...?) */
            tfe = (struct tagfile_entry *)&tcramcache.hdr->tags[tag][*seek];
            *seek = crc_32(tfe->tag_data, strlen(tfe->tag_data), 0xffffffff);
            myidx.tag_seek[tag] = *seek;
        }
        else
#endif /* HAVE_TC_RAMCACHE */
        {
            struct tagfile_entry tfe;

            /* Open the index file, which contains the tag names. */
            if (fds[tag] < 0
                && (fds[tag] = open_tag_fd(&tch, tag, true)) < 0)
                return false;

            /* Skip the header block */
            lseek(fds[tag], myidx.tag_seek[tag], SEEK_SET);

            switch (read_tagfile_entry_and_tag(fds[tag], &tfe,
                                               buf, bufsz))
            {
                case e_SUCCESS_LEN_ZERO:
                    logf("deleted_entry(): SUCCESS");
                    /* FALL THROUGH */
                case e_SUCCESS:
                     break;
                case e_ENTRY_SIZEMISMATCH:
                    logf("delete_entry(): read error #3");
                    return false;
                case e_TAG_TOOLONG:
                    logf("too long tag #4");
                    return false;
                case e_TAG_SIZEMISMATCH:
                    logf("delete_entry(): read error #3");
                    return false;
            }

            myidx.tag_seek[tag] = crc_32(buf, strlen(buf), 0xffffffff);
        }

        if (in_use[tag])
        {
            logf("in use: %d/%d", tag, in_use[tag]);
            continue;
        }

#ifdef HAVE_TC_RAMCACHE
        /* Delete from ram. */
        if (tc_stat.ramcache && tag != tag_filename)
        {
            struct tagfile_entry *tagentry =
                    (struct tagfile_entry *)&tcramcache.hdr->tags[tag][oldseek];
            str_setlen(tagentry->tag_data, 0);
            entries_changed();
        }
#endif /* HAVE_TC_RAMCACHE */

        /* Open the index file, which contains the tag names. */
        if (fds[tag] < 0
            && (fds[tag] = open_tag_fd(&tch, tag, true)) < 0)
            return false;

        /* Skip the header block */
        lseek(fds[tag], oldseek + sizeof(struct tagfile_entry), SEEK_SET);

        /* Debug, print 10 first characters of the tag
        read(fd, buf, 10);
        buf[10]='\0';
        logf("TAG:%s", buf);
        lseek(fd, -10, SEEK_CUR);
        */

        /* Write first data byte in tag as \0 */
        write(fds[tag], "", 1);
    }

    /* Write index entry back into master index. */
    lseek(masterfd, sizeof(struct master_header) +
          (idx_id * sizeof(struct index_entry)), SEEK_SET);
    if (write_index_entries(masterfd, &myidx, 1) != sizeof(struct index_entry))
    {
        logf("delete_entry(): write_error #2");
        return false;
    }

    song_count = -1;
#ifdef TAGCACHE_COMPACT
    if (dead_entries >= 0)
        dead_entries++;
#endif

    return true;
}

static bool delete_entry_in(long idx_id, int masterfd, long count, int *fds,
                            bool sweep_after)
{
    return delete_entry_with(idx_id, masterfd, count, fds, sweep_after,
                             build_idx_buf, build_idx_bufsz);
}

static int cmp_seek(const void *a, const void *b)
{
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

static bool seek_in(const int32_t *sorted, int n, int32_t seek)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (sorted[mid] == seek)
            return true;
        if (sorted[mid] < seek)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

#ifdef HAVE_TC_RAMCACHE
/* The same from the strings in memory, which lie as they do in the files, so only a
   string to delete goes to the disk, with a bit for each place a string can start in
   place of a sorted list. Going over the files took much longer than the whole import
   around it. Filenames aren't in memory: delete_entry_in() has done those. */
static void sweep_unused_tags_ram(long count, int *fds)
{
    tcrc_buffer_lock(); /* the strings are movable, and writing lets others run */
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        struct tagcache_header tch;
        if (TAGCACHE_IS_NUMERIC(tag) || tag == tag_filename)
            continue;

        char *const strings = tcramcache.hdr->tags[tag];
        const long entries = tcramcache.hdr->entry_count[tag];
        long size = sizeof(struct tagcache_header);
        for (long i = 0; i < entries; i++)
        {
            const struct tagfile_entry *tfe =
                (const struct tagfile_entry *)&strings[size];
            if (tfe->tag_length <= 0)
                break;
            size += sizeof(struct tagfile_entry) + tfe->tag_length;
        }

        const size_t words = size / (4 * 32) + 1;
        const int handle = core_alloc(words * sizeof(uint32_t));
        if (handle <= 0)
            continue; /* left in the files, shown in no list of a tag's own */
        core_pin(handle);
        uint32_t *used = core_get_data(handle);
        memset(used, 0, words * sizeof(uint32_t));
        for (long i = 0; i < count; i++)
        {
            const struct index_entry *e = &tcramcache.hdr->indices[i];
            const int32_t seek = e->tag_seek[tag];
            if (!(e->flag & FLAG_DELETED) && seek >= 0 && seek < size)
                used[seek / (4 * 32)] |= 1u << ((seek / 4) % 32);
        }

        for (long pos = sizeof(struct tagcache_header); pos < size; )
        {
            struct tagfile_entry *tfe = (struct tagfile_entry *)&strings[pos];
            if (tfe->tag_data[0] != '\0'
                && !(used[pos / (4 * 32)] & (1u << ((pos / 4) % 32))))
            {
                if (fds[tag] < 0 && (fds[tag] = open_tag_fd(&tch, tag, true)) < 0)
                    break;
                lseek(fds[tag], pos + sizeof(struct tagfile_entry), SEEK_SET);
                write(fds[tag], "", 1);
                str_setlen(tfe->tag_data, 0);
                entries_changed();
            }
            pos += sizeof(struct tagfile_entry) + tfe->tag_length;
        }
        core_unpin(handle);
        core_free(handle);
        do_timed_yield();
    }
    tcrc_buffer_unlock();
}
#endif /* HAVE_TC_RAMCACHE */

/* Every string of the tag files that no entry uses deletes, as
   delete_entry_in() does for one entry's, in one pass over each file */
static void sweep_unused_tags(int masterfd, long count, int *fds)
{
#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache)
    {
        sweep_unused_tags_ram(count, fds);
        return;
    }
#endif
    int handle = core_alloc(count * sizeof(int32_t));
    if (handle <= 0)
        return; /* left in the files, shown in no list of a tag's own */
    core_pin(handle);
    sweep_unused_tags_in(masterfd, count, fds, core_get_data(handle), count);
    core_unpin(handle);
    core_free(handle);
}

/* the same from the disk, with room for count seeks given: NULL, or what
   failed first, as a file that couldn't be read or written, some strings
   then left (the other tags still gone over) */
static const char *sweep_unused_tags_in(int masterfd, long count, int *fds,
                                        int32_t *room, long room_count)
{
    static char failed[48];
    if (room_count < count)
        return "no room";
    int32_t *used = room;
    failed[0] = '\0';
#define SWEEP_FAILED(what, tag) \
    do { if (!failed[0]) snprintf(failed, sizeof(failed), what " %d", tag); } \
    while (0)

    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        struct tagcache_header tch;
        struct index_entry idx;
        if (TAGCACHE_IS_NUMERIC(tag))
            continue;

        /* the seeks still in use, sorted: all of them, or a string in use
           would seem not to be */
        int n = 0;
        long i = 0;
        lseek(masterfd, sizeof(struct master_header), SEEK_SET);
        for (; i < count; i++)
        {
            const struct index_entry *e = &idx;
#ifdef HAVE_TC_RAMCACHE
            if (tc_stat.ramcache)
                e = &tcramcache.hdr->indices[i];
            else
#endif
            if (read_index_entries(masterfd, &idx, 1) != sizeof(idx))
                break;
            if (!(e->flag & FLAG_DELETED))
                used[n++] = e->tag_seek[tag];
        }
        if (i < count)
        {
            SWEEP_FAILED("master read short at tag", tag);
            continue;
        }
        qsort(used, n, sizeof(int32_t), cmp_seek);

        if (fds[tag] < 0 && (fds[tag] = open_tag_fd(&tch, tag, true)) < 0)
        {
            SWEEP_FAILED("no file of tag", tag);
            continue;
        }
        off_t size = ffilesize(fds[tag]);
        off_t pos = sizeof(struct tagcache_header);
        while (pos + (off_t)sizeof(struct tagfile_entry) < size)
        {
            struct tagfile_entry tfe;
            char first;
            lseek(fds[tag], pos, SEEK_SET);
            if (read(fds[tag], &tfe, sizeof(tfe)) != sizeof(tfe))
            {
                SWEEP_FAILED("read short in tag", tag);
                break;
            }
            if (tfe.tag_length <= 0) /* the end, as before */
                break;
            if (read(fds[tag], &first, 1) != 1)
            {
                SWEEP_FAILED("read short in tag", tag);
                break;
            }
            int32_t seek = pos;
            if (first != '\0' && !seek_in(used, n, seek))
            {
                lseek(fds[tag], pos + sizeof(tfe), SEEK_SET);
                if (write(fds[tag], "", 1) != 1)
                    SWEEP_FAILED("write failed in tag", tag);
#ifdef HAVE_TC_RAMCACHE
                if (tc_stat.ramcache && tag != tag_filename)
                {
                    str_setlen(((struct tagfile_entry *)
                                &tcramcache.hdr->tags[tag][pos])->tag_data, 0);
                    entries_changed();
                }
#endif
            }
            pos += sizeof(tfe) + tfe.tag_length;
        }
        do_timed_yield();
    }
#undef SWEEP_FAILED
    return failed[0] ? failed : NULL;
}

static bool delete_entry_buf(long idx_id, char *buf, long bufsz)
{
    struct master_header myhdr;
    int fds[TAG_COUNT];
    int masterfd = open_master_fd(&myhdr, true);
    if (masterfd < 0)
        return false;

    for (int tag = 0; tag < TAG_COUNT; tag++)
        fds[tag] = -1;
    bool ok = delete_entry_with(idx_id, masterfd, myhdr.tch.entry_count, fds,
                                false, buf, bufsz);
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (fds[tag] >= 0)
            close(fds[tag]);
    }
    close(masterfd);
    return ok;
}

static bool delete_entry(long idx_id)
{
    return delete_entry_buf(idx_id, build_idx_buf, build_idx_bufsz);
}

/* the pass at boot that finds each file in the dircache for its reference:
   13000 of them took 84 s on the iPod, in the background */
static bool refs_pass;
/* The dircache made again by a USB session since the files' references were
   taken, which a check finding nothing changed (fp_check_skip()) leaves as
   they are, or the pass stopped for an event: taken again then in the
   background, for the paths not in memory, which a search would otherwise
   read from the disk */
static volatile bool refs_stale;

#ifndef __PCTOOL__
/* The thread's work stopped for USB since the library's last check began
   (tagcache_check_sync()): an import cut short is taken in again only by
   the check after a session (misc.c's usb_after_work()) */
static volatile bool usb_stopped_work;
/* Q_IMPORT_CHANGELOG, Q_UPDATE or Q_REBUILD posted and not taken yet, which
   set nothing that waits for them: USB's wait for the disconnection drops
   one posted before that, and nothing did its work after. The statistics
   of Rockbox's changelog, which a database made anew takes in at its first
   commit, waited for the next database made anew; the menus' update and
   rebuild for being asked for again. Posted again after that session
   (tagcache_thread()). */
static volatile bool changelog_posted, update_posted, rebuild_posted;
#endif

#ifdef TAGCACHE_FINGERPRINT
/* A pass of the check or import under way stopped for USB. By the check's
   end its connection may be over and its event, still queued, no longer
   counted (usb_waits_in_queue()): this keeps its fingerprint unsaved then
   (check_incomplete(), fp_import_end()). Cleared as each begins */
static bool usb_stopped_pass;
#endif

#ifndef __PCTOOL__
/* A USB connection in the queue, anywhere in it, that still waits for the
   disk. One already over, read only after it ended (usb_handover_wanted()),
   is no session: the work goes on, and the thread lets it go as it reads it */
static bool usb_waits_in_queue(void)
{
    if (!usb_handover_wanted()
        || !queue_peek_ex(&tagcache_queue, NULL, 0,
                          QPEEK_FILTER1(SYS_USB_CONNECTED)))
        return false;
    usb_stopped_work = true;
#ifdef TAGCACHE_FINGERPRINT
    usb_stopped_pass = true;
#endif
    return true;
}
#endif

bool tagcache_usb_stopped_work(void)
{
#ifndef __PCTOOL__
    return usb_stopped_work;
#else
    return false;
#endif
}

/**
 * Returns true if there is an event waiting in the queue
 * that requires the current operation to be aborted.
 */
static bool check_event_queue(void)
{
#ifndef __PCTOOL__
    /* Anywhere in the queue, not its head alone: other broadcasts stand
       before SYS_USB_CONNECTED (SYS_USB_LUN_LOCKED always, the charger's
       often), and the thread takes none while it scans. */
    static const long stops[][2] = {
        { Q_STOP_SCAN, Q_STOP_SCAN },
        { SYS_POWEROFF, SYS_POWEROFF },
        { SYS_REBOOT, SYS_REBOOT },
        /* the last four, in the refs pass only: it gives way to an import,
           a check, a sort or Cover Flow's slides after USB, which a screen
           waits for. Files lists find by their paths in memory, so
           references left out cost little. */
        { Q_SYNCED, Q_SYNCED },
        { Q_CHECK_OUTSIDE, Q_CHECK_OUTSIDE },
        { Q_RESORT, Q_RESORT },
        { Q_MAKE_SLIDES, Q_MAKE_SLIDES },
    };
    drop_power_news();
    /* the count in the flags is of the filters after the first */
    return queue_peek_ex(&tagcache_queue, NULL,
                         ARRAYLEN(stops) - (refs_pass ? 1 : 5), stops)
           || usb_waits_in_queue();
#else
    return false;
#endif /* __PCTOOL__ */
}

#ifdef HAVE_TC_RAMCACHE

static void fix_ramcache(void* old_addr, void* new_addr)
{
    ptrdiff_t offpos = new_addr - old_addr;
    for (int i = 0; i < TAG_COUNT; i++)
        tcramcache.hdr->tags[i] += offpos;
}

/* The bytes before hdr in its allocation (tcrc_place_hdr()), which
   tc_stat.ramcache_allocated is counted after: that, and so the kinds and
   the names' bits at the allocation's end, are reckoned from hdr */
static size_t tcrc_pad;

#ifdef HAVE_CPU_CACHE_ALIGN
#define TCRC_PAD_ROOM CACHEALIGN_SIZE
#else
#define TCRC_PAD_ROOM 0
#endif

/* hdr placed in its allocation so that the master index's entries are
   cache-aligned. A read's whole sectors go straight into its buffer
   (file.c), by DMA only if that memory is cache-aligned (ata_dma_setup()),
   else by PIO, about three times as long a sector on the iPod Video. Each of
   load_tagcache()'s reads starts at file offset 32 (the header) plus a
   multiple of 512 entries of 104 bytes, so its first whole sector lands 480
   bytes in: cache-aligned when the entries are. buflib's allocations are
   only word-aligned, and a move can change that, so it is done again at
   each load, with the allocation pinned. The header is cleared when it
   moves: the load sets it. */
static void tcrc_place_hdr(void)
{
    char *base = (char *)tcramcache.hdr - tcrc_pad;
    char *at = base + offsetof(struct ramcache_header, indices);
    const size_t pad = (char *)CACHEALIGN_UP(at) - at;
    if (pad == tcrc_pad)
        return;
    tc_stat.ramcache_allocated += (ssize_t)tcrc_pad - (ssize_t)pad;
    tcrc_pad = pad;
    tcramcache.hdr = (struct ramcache_header *)(base + pad);
    memset(tcramcache.hdr, 0, sizeof(struct ramcache_header));
}

static int move_cb(int handle, void* current, void* new)
{
    (void)handle;
    fix_ramcache(current, new);
    tcramcache.hdr = (struct ramcache_header *)((char *)new + tcrc_pad);
    return BUFLIB_CB_OK;
}

static struct buflib_callbacks ops = {
    .move_callback = move_cb,
    .shrink_callback = NULL,
};

static bool allocate_tagcache(void)
{
    tc_stat.ramcache_allocated = 0;
    tcramcache.handle = 0;
    tcramcache.hdr = NULL;
    tcrc_pad = 0;
    ram_kinds_count = 0;
    music_names_room = 0;

    /* Load the header. */
    struct master_header tcmh;
    int fd = open_master_fd(&tcmh, false);
    if (fd < 0)
        return false;

    close(fd);

    /**
     * Now calculate the required cache size plus
     * some extra space for alignment fixes.
     */
    size_t alloc_size = tcmh.tch.datasize + 256 + TAGCACHE_RESERVE +
        sizeof(struct ramcache_header) + TAG_COUNT*sizeof(void *)
        + TCRC_PAD_ROOM;
#ifdef HAVE_DIRCACHE
    alloc_size += tcmh.tch.entry_count*sizeof(struct dircache_fileref);
#endif
    /* and the entries' kinds, at its end, the names' bits before them */
    const long names_room = tcmh.tch.datasize / 64 + 2 * ARRAYLEN(music_tags);
    alloc_size += tcmh.tch.entry_count + names_room;

#ifdef LIBRARY_ROOMS
    /* what it must leave (the plan above tagcache_playlist_room()): else the
       database stays on the disk. Its files' names and paths come at the
       load, as there's room for them (ramcache_room()) */
    const long avail = ramcache_free();
    const size_t need = alloc_size + ramcache_leaves(tcmh.tch.entry_count);
    if (avail >= 0 && (size_t)avail < need)
    {
        health_note("library: the database kept on the disk, for want of"
                    " %lu KB of %lu KB free",
                    (unsigned long)((need - avail) / 1024),
                    (unsigned long)(avail / 1024));
        return false;
    }
#endif

    int handle = core_alloc_ex(alloc_size, &ops);
    if (handle <= 0)
        return false;

    tcramcache.handle = handle;
    tcramcache.hdr = core_get_data(handle);
    tc_stat.ramcache_allocated = alloc_size;
    ram_kinds_count = tcmh.tch.entry_count;
    music_names_room = names_room;

    memset(tcramcache.hdr, 0, sizeof(struct ramcache_header));
    tcrc_place_hdr();
    memcpy(&current_tcmh, &tcmh, sizeof current_tcmh);
    logf("tagcache: %d bytes allocated.", tc_stat.ramcache_allocated);
    /* Not the room for the files' names too, here at the start: as much again
       took the audio buffer's room, whose shrinking waits for the audio
       thread, which didn't answer yet, and this thread stood still for good.
       load_ramcache takes it. */

    return true;
}

#ifdef HAVE_EEPROM_SETTINGS
static bool tagcache_dumpload(void)
{
    struct statefile_header shdr;
    int fd, rc, handle;

    tcramcache.handle = 0;
    tcramcache.hdr = NULL;

    fd = open_db_fd(TAGCACHE_STATEFILE, O_RDONLY);
    if (fd < 0)
    {
        logf("no tagcache statedump");
        return false;
    }

    /* Check the statefile memory placement */
    rc = read(fd, &shdr, sizeof(struct statefile_header));
    if (rc != sizeof(struct statefile_header)
        || shdr.magic != TAGCACHE_STATEFILE_MAGIC
        || shdr.mh.tch.magic != TAGCACHE_MAGIC)
    {
        logf("incorrect statefile");
        close(fd);
        return false;
    }

    /* Lets allocate real memory and load it */
    handle = core_alloc_ex(shdr.tc_stat.ramcache_allocated, &ops);
    if (handle <= 0)
    {
        logf("alloc failure");
        return false;
    }

    tcramcache.handle = handle;
    tcrc_buffer_lock();
    tcramcache.hdr = core_get_data(handle);
    tcrc_pad = 0; /* the dump is of the bytes from hdr on */
    rc = read(fd, tcramcache.hdr, shdr.tc_stat.ramcache_allocated);
    tcrc_buffer_unlock();

    close(fd);

    if (rc != shdr.tc_stat.ramcache_allocated)
    {
        logf("read failure!");
        core_free(handle);
        return false;
    }

    tc_stat = shdr.tc_stat;

    /* Now fix the pointers */
    fix_ramcache(shdr.hdr, tcramcache.hdr);

    /* Load the tagcache master header (should match the actual DB file header). */
    memcpy(&current_tcmh, &shdr.mh, sizeof current_tcmh);
    entries_changed();

    return true;
}

static bool tagcache_dumpsave(void)
{
    struct statefile_header shdr;
    int fd;

    if (!tc_stat.ramcache)
        return false;

    fd = open_db_fd(TAGCACHE_STATEFILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
    {
        logf("failed to create a statedump");
        return false;
    }

    /* Create the header */
    shdr.magic = TAGCACHE_STATEFILE_MAGIC;
    shdr.hdr = tcramcache.hdr;
    memcpy(&shdr.mh, &current_tcmh, sizeof current_tcmh);
    memcpy(&shdr.tc_stat, &tc_stat, sizeof tc_stat);
    write(fd, &shdr, sizeof shdr);

    /* And dump the data too */
    tcrc_buffer_lock();
    write(fd, tcramcache.hdr, tc_stat.ramcache_allocated);
    tcrc_buffer_unlock();
    close(fd);

    return true;
}
#endif /* HAVE_EEPROM_SETTINGS */

/* a load stopped for USB or switching off, not one that failed: the database
   is as good as before, and is loaded again after */
static bool load_cut_short;

static bool load_tagcache(void)
{
    /* DEBUG: After tagcache commit and dircache rebuild, hdr-sturcture
     * may become corrupt. */

    bool ok = false;
    ssize_t bytesleft;
    int fd;

    /* none from before, as of a buffer just allocated; each entry's is set
       as it loads */
    memset(ram_kinds(), 0, ram_kinds_count);

#ifdef HAVE_DIRCACHE
    /* Wait for any in-progress dircache build to complete */
    dircache_wait();
#endif /* HAVE_DIRCACHE */

    logf("loading tagcache to ram...");

    tcrc_buffer_lock(); /* lock for the rest of the scan, simpler to handle */
    /* pinned: the index's entries cache-aligned for DMA, as a move may have
       left them not; the room counted after that, from hdr */
    tcrc_place_hdr();
    bytesleft = tc_stat.ramcache_allocated - sizeof(struct ramcache_header)
                - ram_kinds_count - music_names_room;

    fd = open_db_fd(TAGCACHE_FILE_MASTER, O_RDONLY);
    if (fd < 0)
    {
        logf("tagcache open failed");
        goto failure;
    }

    struct master_header tcmh;
    if (read_master_header(fd, &tcmh) != sizeof(struct master_header) ||
        tcmh.tch.magic != TAGCACHE_MAGIC)
    {
        logf("incorrect header");
        goto failure;
    }

    /* Master header copy should already match, this can be redundant to do. */
    current_tcmh = tcmh;

    /* Load the master index table. */
    /* in reads of many, and not a call for each of them, letting the UI go
       between them: all at once, 1.2 MB of 13000 songs, it waited 200 ms, as
       the disk is waited on rather than given up below the UI's priority */
#define INDICES_A_READ 512
    if (tcmh.tch.entry_count < 0
        || tcmh.tch.entry_count > bytesleft / (ssize_t)sizeof(struct index_entry))
    {
        logf("too big tagcache.");
        goto failure;
    }
    const ssize_t indices_size =
        tcmh.tch.entry_count * (ssize_t)sizeof(struct index_entry);
    bytesleft -= indices_size;
    for (int done = 0; done < tcmh.tch.entry_count; done += INDICES_A_READ)
    {
        const int count = MIN(INDICES_A_READ, tcmh.tch.entry_count - done);
        if (read_index_entries(fd, &tcramcache.hdr->indices[done], count)
            != count * (ssize_t)sizeof(struct index_entry))
        {
            logf("read error #10");
            goto failure;
        }
        yield();
    }

    close(fd);
    fd = -1;

    /* Load the tags right after the index entries */
    char *p = (char *)&tcramcache.hdr->indices[tcmh.tch.entry_count];

    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        ssize_t rc;

        if (TAGCACHE_IS_NUMERIC(tag))
            continue;

        p = TC_ALIGN_PTR(p, struct tagcache_header, &rc);
        bytesleft -= rc;
        if (bytesleft < (ssize_t)sizeof(struct tagcache_header))
        {
            logf("Too big tagcache #10.5");
            goto failure;
        }

        tcramcache.hdr->tags[tag] = p;

        /* Load the header */
        struct tagcache_header *tch = (struct tagcache_header *)p;
        p += sizeof(struct tagcache_header);
        bytesleft -= sizeof (struct tagcache_header);

        fd = open_tag_fd(tch, tag, false);
        if (fd < 0)
            goto failure;
        tagr_start(fd);

        /* Load the entries for this tag */
        for (tcramcache.hdr->entry_count[tag] = 0;
             tcramcache.hdr->entry_count[tag] < tch->entry_count;
             tcramcache.hdr->entry_count[tag]++)
        {
            /* Abort if we got a critical event in queue */
            if (do_timed_yield() && check_event_queue())
            {
                load_cut_short = true;
                goto failure;
            }

            p = TC_ALIGN_PTR(p, struct tagfile_entry, &rc);
            bytesleft -= rc;
            if (bytesleft < (ssize_t)sizeof(struct tagfile_entry))
            {
                logf("Too big tagcache #10.75");
                goto failure;
            }

            struct tagfile_entry *fe = (struct tagfile_entry *)p;
            off_t pos = tagr.at;

            /* Load the header for the tag itself */
            if (tagr_read_entry(fe) != sizeof(struct tagfile_entry))
            {
                /* End of lookup table. */
                logf("read error #11");
                goto failure;
            }
            /* A damaged file's: read with it, the rest of the file went over
               the filename's room on the stack or past the cache's end */
            if (fe->tag_length < 0)
            {
                logf("corrupt tagfile entry:tag=%d:length", tag);
                goto failure;
            }

            int idx_id = fe->idx_id; /* dircache reference clobbers *fe */
            struct index_entry *idx = &tcramcache.hdr->indices[idx_id];

            if (idx_id != -1 || tag == tag_filename) /* filename NOT optional */
            {
                if (idx_id < 0 || idx_id >= tcmh.tch.entry_count)
                {
                    logf("corrupt tagfile entry:tag=%d:idxid=%d", tag, idx_id);
                    goto failure;
                }

                /* A deleted entry keeps hashes in place of its seeks, to
                   bring its statistics back if the file returns */
                if (idx->tag_seek[tag] != pos && !(idx->flag & FLAG_DELETED))
                {
                    logf("corrupt data structures!:");
                    logf("  tag_seek[%d]=%" PRId32 ":pos=%ld", tag,
                         idx->tag_seek[tag], (long) pos);
                    goto failure;
                }
            }

            /* We have a special handling for the filename tags; neither the
               paths nor the entry headers are stored; only the tagcache header
               and dircache references are. */
            if (tag == tag_filename)
            {
            #ifdef HAVE_DIRCACHE
                if (idx->flag & FLAG_DIRCACHE)
                {
                    /* This flag must not be used yet. */
                    logf("internal error!");
                    goto failure;
                }

                p += sizeof (struct dircache_fileref);
                bytesleft -= sizeof (struct dircache_fileref);
            #endif /* HAVE_DIRCACHE */

                char filename[TAGCACHE_BUFSZ];
                if (fe->tag_length >= (long)sizeof(filename)-1)
                {
                    br_read(&tagr, filename, 10);
                    str_setlen(filename, 10);
                    logf("TAG:%s", filename);
                    logf("too long filename");
                    goto failure;
                }

                /* Without the dircache the names are read only to check the
                   files, or for the tables of the files */
                if ((idx->flag & FLAG_DELETED)
#ifndef HAVE_DIRCACHE
                    || (!global_settings.tagcache_autoupdate
#ifndef __PCTOOL__
                        && ram_names_handle <= 0 && ram_kinds_count <= 0
#endif
                       )
#endif
                    )
                {
                    /* seek over tag data instead of reading */
                    tagr.at += fe->tag_length;
                    continue;
                }

                if (br_read(&tagr, filename, fe->tag_length) != fe->tag_length)
                {
                    logf("read error #12");
                    goto failure;
                }
#ifndef __PCTOOL__
                filename[fe->tag_length] = '\0';
                const uint64_t hash = filename[0] ? itunesdb_path_hash(filename) : 0;
                if (ram_names_count >= ram_names_capacity)
                    ram_names_overflow = true;
                else if (filename[0])
                {
                    struct path_name *names = core_get_data(ram_names_handle);
                    names[ram_names_count].hash = hash;
                    names[ram_names_count].idx_id = idx_id;
                    ram_names_count++;
                }
                /* its kind even if the names and paths have no room */
                if (filename[0])
                    ram_path_add(idx_id, filename, hash);
#endif
                continue;
            }

            bytesleft -= sizeof(struct tagfile_entry) + fe->tag_length;
            if (bytesleft < 0)
            {
                logf("too big tagcache #2");
                logf("tl: %" PRId32, fe->tag_length);
                logf("bl: %ld", (long) bytesleft);
                goto failure;
            }

            p = fe->tag_data;
            rc = br_read(&tagr, p, fe->tag_length);
            p += rc;

            if (rc != fe->tag_length)
            {
                logf("read error #13");
                logf("rc=0x%04x", (unsigned int)rc); // 0x431
                logf("len=0x%04" PRIx32, fe->tag_length); // 0x4000
                logf("pos=0x%04lx", (unsigned long) tagr.at); // 0x433
                logf("tag=0x%02x", tag); // 0x00
                goto failure;
            }
        }

    #ifdef HAVE_DIRCACHE
        if (tag == tag_filename)
            p = (char *)&tcrc_dcfrefs[tcmh.tch.entry_count];
    #endif /* HAVE_DIRCACHE */

        /* not closed again below: the slot may be another thread's by then,
           as close() lets a thread waiting on the file system's lock run */
        close(fd);
        fd = -1;
#ifndef __PCTOOL__
        load_bar_tag(tag + 1);
#endif
    }
#ifndef __PCTOOL__
    load_bar_tag(TAG_COUNT);
#endif

    tc_stat.ramcache_used = tc_stat.ramcache_allocated - bytesleft;
    logf("tagcache loaded into ram!");
    logf("utilization: %d%%", 100*tc_stat.ramcache_used / tc_stat.ramcache_allocated);

    ok = true;

failure:
    if (fd >= 0)
        close(fd);

    tcrc_buffer_unlock();
    return ok;
}
#endif /* HAVE_TC_RAMCACHE */

/* What the stock firmware keeps in iPod_Control besides the songs, as the
   games iTunes puts on an iPod with their sounds (Games_RO): no music of the
   library, though the scan after a sync took their .wav files for songs, an
   album in Cover Flow each. Of iPod_Control only Music, Finder's folder, is
   looked through, and the entries of the rest are removed. */
static bool ipod_control_private(const char *path)
{
    static const char dir[] = "/iPod_Control/";
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    if (strncasecmp(path, dir, sizeof(dir) - 1))
        return false;
    const char *rest = path + sizeof(dir) - 1;
    const char *slash = strchr(rest, '/');
    const size_t len = slash ? (size_t)(slash - rest) : strlen(rest);
    return len != 5 || strncasecmp(rest, "Music", 5);
}

/* Windows's Recycle Bin, which keeps the files deleted in Explorer:
   $RECYCLE.BIN from Vista on, RECYCLED before it on a FAT disk (RECYCLER is
   NTFS's). Only at the top of a volume, where Windows makes it: an album may
   be called Recycled. RECYCLED only in capitals, the short name Windows
   gives it: a folder of one's own called Recycled, there too, stays. */
static bool windows_bin(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    path = GOBBLE_PATH_SEPCH(path);
    return (!strncasecmp(path, "$RECYCLE.BIN", 12)
            && IS_COMP_TERMINATOR(path[12]))
           || (!strncmp(path, "RECYCLED", 8) && IS_COMP_TERMINATOR(path[8]));
}

/* a path with a name of macOS's own in it (is_macos_name()): the "._" file
   beside each song copied with its attributes, which every scan opened and
   turned down, and the Trash, whose songs went into the library; or in
   Windows's Recycle Bin, whose songs did too */
static bool hidden_path(const char *path)
{
    if (windows_bin(path))
        return true;
    for (const char *s = path; (s = strchr(s, '/')); s++)
    {
        if (is_macos_name(s + 1))
            return true;
    }
    return false;
}

#ifndef __PCTOOL__
/* during an import, which checks the files in Finder's folder against
   iTunesDB: looking for each of them took 10 ms after a sync */
static bool check_skips_synced;
/* the files of Finder's folder alone, in the dircache (check_synced_files()) */
static bool check_synced_only;
#endif

#ifdef HAVE_DIRCACHE
/* whether the volume of the path is mounted: the files of one that isn't are
   said to be gone too */
static bool path_volume_mounted(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    const char *rest;
    const int volume = path_strip_volume(path, &rest, false);
    if (volume != ROOT_VOLUME && volume >= 0)
        return volume_ismounted(volume);
#else
    (void)path;
#endif
    return true;
}
#endif

/* The entries the check of the files removes, through the files opened once
   and their strings swept at the end in one pass, as the import's: each by
   itself opened the files, went over all the entries for its strings and
   closed them again, 0.17 s on the iPod */
static int gone_masterfd = -1;
static long gone_count;
static int gone_fds[TAG_COUNT];

static bool remove_gone(long idx_id)
{
    /* by itself while music plays: the sweep takes memory, which the music's
       buffer would give up, stopping it */
    if (audio_status() & AUDIO_STATUS_PLAY)
        return delete_entry(idx_id);
    if (gone_masterfd < 0)
    {
        struct master_header hdr;
        gone_masterfd = open_master_fd(&hdr, true);
        if (gone_masterfd < 0)
            return false;
        gone_count = hdr.tch.entry_count;
        for (int tag = 0; tag < TAG_COUNT; tag++)
            gone_fds[tag] = -1;
    }
    return delete_entry_in(idx_id, gone_masterfd, gone_count, gone_fds, true);
}

static void remove_gone_done(void)
{
    if (gone_masterfd < 0)
        return;
    /* not for music started meanwhile, whose buffer would give the sweep its
       memory: the strings stay in the files, as when there's none */
    if (!(audio_status() & AUDIO_STATUS_PLAY))
        sweep_unused_tags(gone_masterfd, gone_count, gone_fds);
    for (int tag = 0; tag < TAG_COUNT; tag++)
    {
        if (gone_fds[tag] >= 0)
            close(gone_fds[tag]);
    }
    close(gone_masterfd);
    gone_masterfd = -1;
}

#if !defined(__PCTOOL__) && !defined(PLUGIN)
bool tagcache_track_deletable(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    const uint8_t *kind = tc_stat.ready ? ram_kinds_byte(idx_id) : NULL;
    if (!kind || idx_id >= current_tcmh.tch.entry_count
        || (tcramcache.hdr->indices[idx_id].flag & FLAG_DELETED)
        || (*kind & RAM_KIND_MASK) != 1 || (*kind & RAM_KIND_MARKED)
        || !(*kind & RAM_KIND_OUTSIDE))
        return false;
    const struct mp3entry *id3 = audio_current_track();
    return !((audio_status() & AUDIO_STATUS_PLAY) && id3
             && id3->tagcache_idx == idx_id + 1);
#else
    (void)idx_id;
    return false;
#endif
}

bool tagcache_entry_deleted(int idx_id)
{
#ifdef HAVE_TC_RAMCACHE
    return tc_stat.ready && tc_stat.ramcache && tcramcache.hdr && idx_id >= 0
           && idx_id < current_tcmh.tch.entry_count
           && (tcramcache.hdr->indices[idx_id].flag & FLAG_DELETED);
#else
    (void)idx_id;
    return false;
#endif
}

/* a file the FAT marks read-only, as a Mac's Locked does: by its folder's
   entry. remove() doesn't look at the mark */
static bool read_only_file(char *path)
{
    char *slash = strrchr(path, '/');
    if (!slash)
        return false;
    *slash = '\0';
    DIR *dir = opendir(slash == path ? "/" : path);
    *slash = '/';
    bool read_only = false;
    struct dirent *entry;
    while (dir && (entry = readdir(dir)))
    {
        if (!strcasecmp(entry->d_name, slash + 1))
        {
            read_only = dir_get_info(dir, entry).attribute & ATTR_READ_ONLY;
            break;
        }
    }
    if (dir)
        closedir(dir);
    return read_only;
}

/* the entry's path into path, through a search held open: false if it has
   none */
static bool entry_path(struct tagcache_search *tcs, int idx_id, char *path,
                       size_t size)
{
    return tagcache_retrieve(tcs, idx_id, tcs->type, path, size)
           && path[0] == '/';
}

bool tagcache_track_read_only(int idx_id)
{
    struct tagcache_search tcs;
    char path[MAX_PATH];
    if (!tagcache_search(&tcs, tag_filename))
        return false;
    const bool read_only = entry_path(&tcs, idx_id, path, sizeof(path))
                           && read_only_file(path);
    tagcache_search_finish(&tcs);
    return read_only;
}

/* the file at path isn't there, as the volume it's on says for sure: not
   one that couldn't be read */
static bool file_gone(const char *path)
{
#ifdef HAVE_DIRCACHE
    if (!path_volume_mounted(path))
        return false;
#endif
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        close(fd);
        return false;
    }
    return errno == ENOENT && !dir_exists(path);
}

/* The file goes first: an entry deleted before a file that stays would be
   added again by a scan, as new. One already gone, as by a cut between the
   two or over USB with music playing, which the check after USB passes over:
   its entry alone, as that check would. The entry as remove_gone() deletes
   one gone while music plays, by itself, the strings no other entry has
   cleared there and then: no sweep, which takes memory. Under the queue's
   lock, which the storage thread holds as it writes the plays and places
   queued (an entry it read before the delete would go back as not deleted),
   with a search held open, which keeps a commit from starting meanwhile, and
   fails during one. */
bool tagcache_delete_track(int idx_id, char *path, size_t size)
{
    struct tagcache_search tcs;
    if (!tagcache_track_deletable(idx_id) || !tagcache_search(&tcs, tag_filename))
        return false;
    bool ok = entry_path(&tcs, idx_id, path, size);
    const char *bare = path;
#ifdef HAVE_MULTIVOLUME
    if (ok)
        path_strip_volume(path, &bare, false);
#endif
    /* its own file alone: never a folder, nor in iPod_Control, whose
       folders other than Finder's are the iPod's own */
    static const char ipod_control[] = "/iPod_Control/";
    const struct mp3entry *id3 = audio_current_track();
    ok = ok && strncasecmp(bare, ipod_control, sizeof(ipod_control) - 1)
         && !itunesdb_synced_path(path) && !hidden_path(path)
         && !dir_exists(path)
         /* nor the track playing, by its path too */
         && !((audio_status() & AUDIO_STATUS_PLAY) && id3
              && itunesdb_path_hash(id3->path) == itunesdb_path_hash(path));
    /* its size, for About's count of the audio (disk_use.c) */
    if (ok)
        disk_use_removing(path);
    /* removed now or gone already; a remove() that failed after its
       directory entry went has it gone too */
    ok = ok && (file_gone(path)
                || (!read_only_file(path)
                    && (remove(path) == 0 || file_gone(path))));
    if (ok)
    {
        disk_use_removed();
        /* and the Mac's "._" file beside it, as a playlist's Delete takes
           it: nothing lists it */
        const char *base = strrchr(path, '/');
        char mac[MAX_PATH + 2];
        if (base && (size_t)snprintf(mac, sizeof(mac), "%.*s/._%s",
                                     (int)(base - path), path, base + 1)
                    < sizeof(mac)
            && !dir_exists(mac))
            remove(mac);
        /* the UI's own room for the read of its name */
        static char name_buf[TAGCACHE_BUFSZ];
        mutex_lock(&command_queue_mutex);
        const bool written = delete_entry_buf(idx_id, name_buf,
                                              sizeof(name_buf));
        /* gone from the lists all the same, as delete_entry_with() marks it
           first; after a boot its row comes back without a file, and a
           Delete of it, or the check after USB, removes its entry */
#ifdef HAVE_TC_RAMCACHE
        if (tc_stat.ramcache && tcramcache.hdr)
        {
            tcramcache.hdr->indices[idx_id].flag |= FLAG_DELETED;
            entries_changed();
        }
#endif
        mutex_unlock(&command_queue_mutex);
        if (!written)
            health_note("delete: entry %d not written, its file gone: %s",
                        idx_id, path);
        /* for the next pass over the playlists made on the iPod
           (lp_index_all()), which drops its line from those whose index
           has it */
        lp_gone_note(path);
        lp_gone_flush();
        /* the lists of its show made again, from memory */
        states_generation++;
    }
    tagcache_search_finish(&tcs);
    return ok;
}
#endif

#ifdef HAVE_DIRCACHE
/* where the last entry's file was found, for the next: the entries are in
   their folders' order */
static struct dircache_hint check_hint;
#endif

#if !defined(__PCTOOL__) && !defined(PLUGIN)
/* A song of Finder's folder whose file is gone though iTunesDB lists it, as
   deleted there by hand, or by a program that leaves iTunesDB as it was: it
   stayed listed and didn't play. Looked for in the dircache alone, which no
   disk is read for, and removed only when the cache knows its folder whole
   and says so for sure. One whose reference, as the walk of Finder's folder
   gave it (synced_walk()), names its path as a search would find it is
   there, with nothing looked for. 0 kept, 2 removed. */
static int check_synced_file(long idx_id, const char *path)
{
#ifdef HAVE_DIRCACHE
    struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    if (dircache_fileref_names(&tcrc_dcfrefs[idx_id], path))
    {
        idx->flag |= FLAG_DIRCACHE;
        return 0;
    }
    const int rc = dircache_search_next(DCS_CACHED_PATH | DCS_UPDATE_FILEREF,
                                        &tcrc_dcfrefs[idx_id], path,
                                        &check_hint);
    if (rc > 0)
        idx->flag |= FLAG_DIRCACHE;
    /* 0: a folder of the path not in the cache whole, or not there at all,
       which the cache alone can't tell, as the fingerprint's walk can't */
    if (rc >= 0)
        return 0;
    if (errno != ENOENT || !path_volume_mounted(path))
    {
        check_failed();
        return 0;
    }
#else
    /* the simulator's, from the host at once */
    if (file_exists(path))
        return 0;
#endif
    if (!remove_gone(idx_id))
    {
        check_failed();
        return 0;
    }
    lp_gone_note(path);
    return 2;
}
#endif

#if defined(HAVE_DIRCACHE) && !defined(PLUGIN) && !defined(__PCTOOL__)
/* The check's look at a file the dircache has no room for: from the disk,
   it read the file's folder from its start, so the songs of a large folder
   took the square of its size, the gone ones each all of it. The folder's
   names are read once instead, as FAT compares them (strcasecmp()), into
   room taken at the check's start with the music stopped; NULL names
   without it. */
#define CHECK_FOLDER_NAMES 65536 /* a FAT folder's entries at most */
struct check_folder
{
    int handle;
    uint32_t *names; /* crc_32() of each, sorted */
    long count;      /* -1 for none read, -2 for one that couldn't be */
    char path[MAX_PATH];
};
static struct check_folder check_folder = { .count = -1 };

static void check_folder_take(void)
{
    struct dircache_info info;
    dircache_get_info(&info);
    if (!info.full_count || (audio_status() & AUDIO_STATUS_PLAY))
        return;
    const int handle = core_alloc(CHECK_FOLDER_NAMES * sizeof(uint32_t));
    if (handle <= 0)
        return;
    core_pin(handle);
    check_folder = (struct check_folder){ .handle = handle,
                                          .names = core_get_data(handle),
                                          .count = -1 };
}

static void check_folder_free(void)
{
    if (check_folder.handle > 0)
        core_free(check_folder.handle);
    check_folder = (struct check_folder){ .count = -1 };
}

static uint32_t check_name_crc(const char *name)
{
    char folded[MAX_PATH];
    size_t n = 0;
    for (; name[n] && n < sizeof(folded); n++)
        folded[n] = tolower((unsigned char)name[n]);
    return crc_32(folded, n, 0xffffffff);
}

static int cmp_name_crc(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void check_folder_read(const char *dir, size_t len)
{
    check_folder.count = -2;
    if (len >= sizeof(check_folder.path))
        return;
    memcpy(check_folder.path, dir, len);
    check_folder.path[len] = '\0';
    DIR *d = opendir(len ? check_folder.path : "/");
    if (!d)
    {
        /* gone, and every file in it */
        if (errno == ENOENT && path_volume_mounted(dir))
            check_folder.count = 0;
        return;
    }
    long count = 0;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d)) && count < CHECK_FOLDER_NAMES)
    {
        check_folder.names[count++] = check_name_crc(e->d_name);
        do_timed_yield();
    }
    const bool whole = !e && errno == 0;
    closedir(d);
    if (!whole)
        return;
    qsort_yielding(check_folder.names, count, sizeof(uint32_t), cmp_name_crc);
    check_folder.count = count;
}

/* 1 if path's file is among its folder's names, 0 if not, -1 if they
   couldn't be read */
static int check_folder_has(const char *path)
{
    const char *slash = strrchr(path, PATH_SEPCH);
    if (!check_folder.names || !slash)
        return -1;
    const size_t len = slash - path;
    if (check_folder.count == -1 || strncmp(path, check_folder.path, len)
        || check_folder.path[len] != '\0')
        check_folder_read(path, len);
    if (check_folder.count < 0)
        return -1;
    const uint32_t crc = check_name_crc(slash + 1);
    long lo = 0, hi = check_folder.count;
    while (lo < hi)
    {
        const long mid = lo + (hi - lo) / 2;
        if (check_folder.names[mid] < crc)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < check_folder.count && check_folder.names[lo] == crc;
}
#endif

/* An entry's file, looked for: 0 for one of Finder's, which the import goes
   by or check_synced_file() keeps, 1 for one that's there, 2 for one gone,
   whose entry is removed */
static int check_file_ref(long idx_id, const char *path, bool auto_update)
{
#ifndef __PCTOOL__
    if (check_skips_synced && itunesdb_synced_path(path))
        return 0;
#ifndef PLUGIN
    if (check_synced_only)
        return itunesdb_synced_path(path) ? check_synced_file(idx_id, path)
                                          : 0;
#endif
#endif
    /* one of macOS's, or of iPod_Control's other folders, from a scan before
       they were passed over */
    if (auto_update && (hidden_path(path) || ipod_control_private(path)))
    {
        if (remove_gone(idx_id))
            return 2;
        check_failed();
        return 1;
    }
#ifdef HAVE_DIRCACHE
    struct index_entry *idx = &tcramcache.hdr->indices[idx_id];
    unsigned int searchflag;
    if (!auto_update)
    {
        if (idx->flag & FLAG_DIRCACHE) /* already found */
            return 1;
        searchflag = DCS_CACHED_PATH; /* attempt to load cache references */
    }
    else /* If auto updating, check storage too */
    {
        searchflag = DCS_STORAGE_PATH;
#if !defined(PLUGIN) && !defined(__PCTOOL__)
        /* the dircache first, then the folder's names (check_folder) */
        if (check_folder.names)
            searchflag = DCS_CACHED_PATH;
#endif
    }

    /* from where the last was found: from the start of the path, 13000 songs
       outside Finder's folder, in 1000 artists' folders, took 54 s, at every
       boot and connection. One not found so is looked for from the start, which
       says if it's gone. */
    int rc_cache = dircache_search_next(searchflag | DCS_UPDATE_FILEREF,
                                        &tcrc_dcfrefs[idx_id], path, &check_hint);
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    /* 0: its folder not in the cache whole */
    if (rc_cache == 0 && auto_update && searchflag == DCS_CACHED_PATH)
    {
        const int has = check_folder_has(path);
        if (has > 0)
            return 1;
        if (has == 0)
            goto gone;
        rc_cache = dircache_search_next(DCS_STORAGE_PATH | DCS_UPDATE_FILEREF,
                                        &tcrc_dcfrefs[idx_id], path,
                                        &check_hint);
    }
#endif

    if (rc_cache > 0)           /* in cache and we have fileref */
        idx->flag |= FLAG_DIRCACHE;
    /* 0: not in cache but okay. A file that isn't there fails with ENOENT
       in errno: compared with the result itself, none was ever removed */
    if (rc_cache >= 0 || !auto_update)
        return 1;
    if (errno != ENOENT || !path_volume_mounted(path))
    {
        check_failed();
        return 1;
    }
#else
    if (file_exists(path))
        return 1;
#endif /* HAVE_DIRCACHE */
#if defined(HAVE_DIRCACHE) && !defined(PLUGIN) && !defined(__PCTOOL__)
gone:
#endif
    logf("Entry no longer valid.");
    logf("-> %s", path);
    if (!remove_gone(idx_id))
    {
        check_failed();
        return 1;
    }
#if !defined(__PCTOOL__) && !defined(PLUGIN)
    /* out of the playlists made on the iPod too, at Updating Library */
    lp_gone_note(path);
#endif
    return 2;
}

#ifndef __PCTOOL__
/* A bar at the nth entry of a pass over the database. The check's: the
   songs gone outside Finder's folder, the first; Finder's after the walk of
   its folder, under the check's phase, also after its commit, to a unit
   short of the bar's end, which the check's own end after its last
   entry still has to come. Each file gone took 0.17 s to remove, and a
   hundred left a bar by those alone empty. Under the load, the pass after
   it over the files gone after a sync (load_bar_pass()). Under the counts,
   Finder's after them (counts_bar_pass()). */
static void check_bar_entry(long n)
{
    if (scan_outside)
        import_done = MAX(import_done, MIN(n, check_walk_at));
    else if (import_phase == TAGCACHE_IMPORT_LOADING)
        load_bar_pass(n);
    else if (!check_synced_only)
        return;
    else if (import_phase == TAGCACHE_IMPORT_CHECKING)
        import_done = MAX(MIN(check_pass_at + n, import_total - 1), 0);
    else if (import_phase == TAGCACHE_IMPORT_COUNTS)
        counts_bar_pass(n);
}
#endif

#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__)
/* The files of the entries looked for, by their paths in memory. The paths
   stay where they are for it, and Finder's are passed over without a copy:
   a copy, a lookup of the paths and a look at the queue for every one took
   0.31 s for 13000, a look at Finder's paths still 0.17 s. */
static void ram_check_file_refs(char *buf, size_t bufsz, bool auto_update,
                                int *deleted)
{
    const char *base = core_get_data_pinned(ram_paths_handle);
    const uint32_t *offsets = (const uint32_t *)base;
    const char *pool = (const char *)(offsets + ram_paths_count);
    for (long i = 0; i < current_tcmh.tch.entry_count; i++)
    {
        if (!(i & 63) && check_event_queue())
            break;
        do_timed_yield();
        processed_dir_count++;
        check_bar_entry(i);
        if (check_skips_synced && i < ram_kinds_count
            && !(ram_kinds()[i] & RAM_KIND_OUTSIDE))
            continue;
        if (check_synced_only && i < ram_kinds_count
            && (ram_kinds()[i] & RAM_KIND_OUTSIDE))
            continue;
        uint32_t off = offsets[i];
        /* none for a name empty */
        if (!off || (tcramcache.hdr->indices[i].flag & FLAG_DELETED))
            continue;
        strmemccpy(buf, pool + off - 1, bufsz);
        int res = check_file_ref(i, buf, auto_update);
        *deleted += res == 2;
#ifdef TAGCACHE_FINGERPRINT
        if (res == 1 && scan_outside && !scan_walks_folder_of(buf))
            outside_unwalked++;
#endif
    }
    core_put_data_pinned((void *)base);
}
#endif

static bool check_deleted_file_refs(bool auto_update)
{
    int fd;
    bool ret = true;
    char buf[TAGCACHE_BUFSZ];
    const int bufsz = sizeof(buf);
    struct tagfile_entry tfe;
    struct tagcache_header hdr;

    logf("reverse scan...");

#ifdef HAVE_DIRCACHE
    /* not while a commit has it unloaded: its entries are written below, and
       the database can be bigger than its room by then */
    if (tcramcache.handle > 0 && tc_stat.ramcache)
        tcrc_buffer_lock();
    else
        return false;
    /* Wait for any in-progress dircache build to complete */
    dircache_wait();
#else
    if (!auto_update)
        return false;
#endif

    processed_dir_count = 0;
    int deleted = 0;
    bool cut = false;
    refs_pass = !auto_update;
    refs_stale = false;
#ifdef HAVE_DIRCACHE
    dircache_hint_init(&check_hint);
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    if (auto_update)
        check_folder_take();
#endif
#endif
#ifndef __PCTOOL__
    /* the check's first pass: its bar planned, the dircache built */
    if (scan_outside)
        check_bar_plan();
#endif

#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__)
    /* From the paths in memory when they're all there: read from the filename
       file, 13000 of them took 0.44 s at every USB connection */
    if (ram_paths_all())
    {
        fd = -1;
        ram_check_file_refs(buf, bufsz, auto_update, &deleted);
        goto wend_finished;
    }
#endif

    fd = open_tag_fd(&hdr, tag_filename, false); /* open read only*/

    if (fd < 0)
    {
        logf(TAGCACHE_FILE_INDEX " open fail", tag_filename);
#ifdef HAVE_DIRCACHE
        /* the cache locked above, which kept it from moving from then on */
        tcrc_buffer_unlock();
#if !defined(PLUGIN) && !defined(__PCTOOL__)
        check_folder_free();
#endif
#endif
        refs_pass = false;
        return false;
    }

    tagr_start(fd);

    while (!check_event_queue())
    {
        /* first, as most go on to the next at once: at the end, the 13000 found
           already in the dircache read their names for 200 ms without it */
        do_timed_yield();
        int res = tagr_read_entry_and_tag(&tfe, buf, bufsz);
        processed_dir_count++;
#ifndef __PCTOOL__
        check_bar_entry(processed_dir_count);
#endif

        switch (res)
        {
            case e_ENTRY_SIZEMISMATCH:
                logf("size mismatch entry EOF?"); /* likely EOF */
                /* whole at the file's end, nothing of an entry read there:
                   the fingerprint goes by it (check_incomplete()) */
                ret = tagr.at == (off_t)sizeof(struct tagcache_header)
                                 + hdr.datasize;
                goto wend_finished;
            case e_TAG_TOOLONG:
                logf("too long tag");
                ret = false;
                goto wend_finished;
            case e_TAG_SIZEMISMATCH:
                logf("size mismatch tag - read error #14");
                ret = false;
                goto wend_finished;
            case e_SUCCESS:
                break;
            case e_SUCCESS_LEN_ZERO:
                continue;
        }

        res = check_file_ref(tfe.idx_id, buf, auto_update);
        deleted += res == 2;
#ifdef TAGCACHE_FINGERPRINT
        if (res == 1 && scan_outside && !scan_walks_folder_of(buf))
            outside_unwalked++;
#endif
    }
    /* stopped for an event: the rest taken after it (Q_FILE_REFS) */
    cut = true;

wend_finished:

#ifdef HAVE_DIRCACHE
    if (tcramcache.handle > 0)
        tcrc_buffer_unlock();
#if !defined(PLUGIN) && !defined(__PCTOOL__)
    check_folder_free();
#endif
#endif
    if (fd >= 0)
        close(fd);
    refs_pass = false;
    if (cut)
    {
        refs_stale = true;
#ifndef __PCTOOL__
        queue_post(&tagcache_queue, Q_FILE_REFS, 0);
#endif
    }
    /* after the unlock: the sweep locks the strings in memory itself */
    remove_gone_done();
    logf("done");

#ifndef __PCTOOL__
    /* the check's bar on to its walk */
    if (scan_outside)
        import_done = check_walk_at;
#endif
    if (deleted > 0)
    {
        /* what's made from the database goes by this, as after an import that
           removed songs: the lists kept, the prepared one of all songs, Cover
           Flow's albums. A commit counts one too, but with no song new, none
           comes */
        current_tcmh.commitid++;
#ifdef TAGCACHE_SORT_FIELDS
        if (update_master_header())
            order_mark_follow(current_tcmh.commitid - 1);
#else
        update_master_header();
#endif
#if !defined(__PCTOOL__) && !defined(PLUGIN)
        /* the songs gone, kept for the playlists made on the iPod */
        lp_gone_flush();
#endif
    }

    return ret;
}

#if !defined(__PCTOOL__) && !defined(PLUGIN)
#if defined(HAVE_DIRCACHE) && defined(HAVE_TC_RAMCACHE)
/* Finder's files given to their entries by one walk of its folder in the
   dircache, before each entry is looked at (check_synced_file()): 22,835
   songs each looked for by its path took 2.55 s on the iPod, a search going
   over its folder's entries for each. A file whose path hashes as an entry's
   path (itunesdb_path_hash()) has its reference put in the entry, if it's
   one the check looks at; the look takes it as found only if the reference
   names the entry's path as a search would, and looks for any other as
   before. With the paths in memory and their table whole, as for the look
   itself, else none is given. */
static void synced_walk(void)
{
    if (!ram_paths_all() || ram_names_handle <= 0 || ram_names_overflow
        || tcramcache.handle <= 0 || !tc_stat.ramcache)
        return;
    /* on the first volume, by its name, as the entries' paths have it */
#ifdef HAVE_MULTIVOLUME
    char top[VOL_MAX_LEN + sizeof(ITUNESDB_MUSIC_DIR) + 1];
    strcpy(top + make_volume_root(0, top), ITUNESDB_MUSIC_DIR);
#else
    const char *top = ITUNESDB_MUSIC_DIR;
#endif
    struct dircache_walk walk;
    if (dircache_walk_start(&walk, top) <= 0)
        return;

    tcrc_buffer_lock();
    const char *base = core_get_data_pinned(ram_paths_handle);
    const uint32_t *offsets = (const uint32_t *)base;
    const char *pool = (const char *)(offsets + ram_paths_count);
    const struct path_name *names = core_get_data_pinned(ram_names_handle);
    const long count = MIN(current_tcmh.tch.entry_count, ram_paths_count);
    char dirname[MAX_PATH], name[MAX_PATH], dirpath[MAX_PATH];
    int dir = 0;
    uint64_t dir_hash = 0;
    /* to the walk's end, a change of the cache, or the walk's own bound,
       which lists that go round meet: the songs not given a file are looked
       for one by one after it, as before */
    for (long n = 0; ; n++)
    {
        if (!(n & 63) && check_event_queue())
            break;
        do_timed_yield();
        /* the bar by the files walked, to Finder's pass */
        walk_bar(n);
        struct dircache_fileref ref;
        if (dircache_walk_next(&walk, dirname, name, sizeof(name), &ref) <= 0)
            break;
        if (walk.dir.idx != dir)
        {
            dir = walk.dir.idx;
            snprintf(dirpath, sizeof(dirpath), ITUNESDB_MUSIC_DIR "/%s",
                     dirname);
            dir_hash = itunesdb_path_hash_in(dirpath, "");
        }
        const long at = find_hash(names, ram_names_count,
                                  itunesdb_path_hash_name(dir_hash, name));
        if (at < 0)
            continue;
        /* as ram_check_file_refs() and check_file_ref() pick them */
        const long i = names[at].idx_id;
        if (i < 0 || i >= count || !offsets[i]
            || (tcramcache.hdr->indices[i].flag & FLAG_DELETED)
            || (i < ram_kinds_count && (ram_kinds()[i] & RAM_KIND_OUTSIDE))
            || !itunesdb_synced_path(pool + offsets[i] - 1))
            continue;
        tcrc_dcfrefs[i] = ref;
    }
    core_put_data_pinned((void *)names);
    core_put_data_pinned((void *)base);
    tcrc_buffer_unlock();
}
#endif

/* the last look below's, for Updating Play Counts' line in health.log:
   whether it ran past its conditions, and its ticks: all of it, its wait
   for the dircache and its walk of Finder's folder */
static struct { bool ran; long ticks, waited, walk; } synced_times;

/* Updating Library's look for the files of Finder's folder, which iTunesDB
   lists whether they're there or not (check_synced_file()). Only with no
   import due: an import, after a sync, gives a song Finder moved the numbers
   of its old entry, whose file is gone, as it removes it (itunesdb.c
   update_entry()). Only with the dircache built whole: else none are looked
   for, as before, which health.log says once. */
static void check_synced_files(void)
{
    const long start = current_tick;
    memset(&synced_times, 0, sizeof(synced_times));
    if (itunesdb_changed() || itunesdb_pass_due())
        return;
#ifdef HAVE_DIRCACHE
    /* none without the database in memory (check_deleted_file_refs()), nor
       a wait for the dircache then */
    if (tcramcache.handle <= 0 || !tc_stat.ramcache)
        return;
#endif
    /* Scanning Synced Songs from here, its wait for the dircache too */
    const int part = import_part;
    import_part = IMPORT_PART_SYNCED;
#ifdef HAVE_DIRCACHE
    static bool said;
    struct dircache_info info;
    const long wait_start = current_tick;
    dircache_wait();
    synced_times.waited = current_tick - wait_start;
    dircache_get_info(&info);
    if (info.status != DIRCACHE_READY)
    {
        if (!said)
            health_note("library check: files in Finder's folder not looked"
                        " for, the dircache not ready");
        said = true;
        import_part = part;
        return;
    }
#endif
    synced_times.ran = true;
    const bool skips = check_skips_synced, outside = scan_outside;
    check_skips_synced = scan_outside = false;
    check_synced_only = true;
#if defined(HAVE_DIRCACHE) && defined(HAVE_TC_RAMCACHE)
    const long walk_start = current_tick;
    synced_walk();
    synced_times.walk = current_tick - walk_start;
#endif
    const bool looked = check_deleted_file_refs(true);
#ifdef TAGCACHE_FINGERPRINT
    synced_pass_done = looked;
#else
    (void)looked;
#endif
    check_synced_only = false;
    check_skips_synced = skips;
    scan_outside = outside;
    import_part = part;
    synced_times.ticks = current_tick - start;
#ifdef TAGCACHE_COMPACT
    /* the entries of the songs it removed left out */
    compact_and_reload();
#endif
}
#endif

/* Note that this function must not be inlined, otherwise the whole point
 * of having the code in a separate function is lost.
 */
static void NO_INLINE check_ignore(const char *dirname,
    int *ignore, int *unignore)
{
    char newpath[MAX_PATH];
    const int bufsz = sizeof(newpath);

    /* check for a database.ignore file */
    snprintf(newpath, bufsz, "%s/database.ignore", dirname);
    *ignore = file_exists(newpath);
    /* check for a database.unignore file */
    snprintf(newpath, bufsz, "%s/database.unignore", dirname);
    *unignore = file_exists(newpath);
}

/* max roots on native. on application more can be added via malloc() */
#define MAX_STATIC_ROOTS 12

static struct search_roots_ll {
    const char *path;
    struct search_roots_ll * next;
} roots_ll[MAX_STATIC_ROOTS];

/* check if the path is already included in the search roots, by the
 * means that the path itself or one of its parents folders is in the list */
static bool search_root_exists(const char *path)
{
    struct search_roots_ll *this;
    for(this = &roots_ll[0]; this; this = this->next)
    {
        size_t root_len = strlen(this->path);
        /* check if the link target is inside of an existing search root
         * don't add if target is inside, we'll scan it later */
        if (!strncmp(this->path, path, root_len))
            return true;
    }
    return false;
}

#ifdef APPLICATION
/*
 * This adds a path to the search roots, possibly during traveling through
 * the filesystem. It only adds if the path is not inside an already existing
 * search root.
 *
 * Returns true if it added the path to the search roots
 *
 * Windows 2000 and greater supports symlinks, but they don't provide
 * realpath() or readlink(), and symlinks are rarely used on them so
 * ignore this for windows for now
 **/
static bool add_search_root(const char *name)
{
    (void)name;
#ifndef WIN32
    struct search_roots_ll *this, *prev = NULL;
    char target[MAX_PATH];
    const int target_bufsz = sizeof(target);
    /* Okay, realpath() is almost completely broken on android
     *
     * It doesn't accept NULL for resolved_name to dynamically allocate
     * the resulting path; and it assumes resolved_name to be PATH_MAX
     * (actually MAXPATHLEN, but it's the same [as of 2.3]) long
     * and blindly writes to the end if it
     *
     * therefore use sufficiently large static storage here
     * Note that PATH_MAX != MAX_PATH
     **/
    static char abs_target[PATH_MAX];
    ssize_t len;

    len = readlink(name, target, target_bufsz-1);
    if (len < 0)
        return false;

    str_setlen(target, len);
    if (realpath(target, abs_target) == NULL)
        return false;

    if (search_root_exists(abs_target))
        return false;

    /* get the end of the list */
    for(this = &roots_ll[0]; this; prev = this, this = this->next);

    if (prev)
    {
        size_t len = strlen(abs_target) + 1; /* count \0 */
        this = malloc(sizeof(struct search_roots_ll) + len );
        if (!this || len > MIN(PATH_MAX, MAX_PATH))
        {
            logf("Error at adding a search root: %s", this ? "path too long":"OOM");
            free(this);
            prev->next = NULL;
            return false;
        }
        this->path = ((char*)this) + sizeof(struct search_roots_ll);
        strcpy((char*)this->path, abs_target); /* ok to cast const away here */
        this->next = NULL;
        prev->next = this;
        logf("Added %s to the search roots\n", abs_target);
        return true;
    }
#endif
    return false;
}

static int free_search_root_single(struct search_roots_ll * start)
{
    if (start < &roots_ll[0] && start >= &roots_ll[MAX_STATIC_ROOTS])
    {
        free(start->next);
        return sizeof(struct search_roots_ll);
    }
    return 0;
}

static int free_search_roots(struct search_roots_ll * start)
{
    int ret = 0;
    if (start->next)
    {
        ret += free_search_root_single(start->next);
    }
    return ret;
}
#else /* native, simulator */
#define add_search_root(a) do {} while(0)
#define free_search_roots(a) do {} while(0)
#endif

/* Rockbox's own folder: it has no music, as its database.ignore says, but
   the scan went through all of it, 500 files on the iPod, for a
   database.unignore that isn't there */
static bool rockbox_dir(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    return !strcasecmp(path, ROCKBOX_DIR);
}

/* Finder's, with iTunesDB's songs */
static bool finder_dir(const char *path)
{
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &path, false);
#endif
    return !strcasecmp(path, "/iPod_Control");
}

/* Whether the scan goes into the folder at path, by where it is (its name's
   own filters are is_dotdir_name() and is_macos_name()): outside, as the
   check of the songs outside Finder's folder does, passing over Finder's */
static bool scan_enters(const char *path, bool outside)
{
    return !rockbox_dir(path) && !(outside && finder_dir(path))
           && !ipod_control_private(path) && !windows_bin(path);
}

#ifndef __PCTOOL__
/* An image of a folder outside Finder's, as a cover may be. Finder's photos
   aren't covers. */
static bool outside_image(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot || (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg")
                 && strcasecmp(dot, ".png") && strcasecmp(dot, ".bmp")))
        return false;
    const char *p = path;
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &p, false);
#endif
    return strncasecmp(p, "/Photos/", 8) != 0;
}

/* Such an image, in a sum of their names, sizes and times, in any order,
   which tells that a cover was saved again, added or taken away */
static void add_outside_image(const char *path, const struct dirinfo *info)
{
    if (!outside_image(path))
        return;
    const char *p = path;
#ifdef HAVE_MULTIVOLUME
    path_strip_volume(path, &p, false);
#endif
    uint32_t h = 2166136261u;
    for (const unsigned char *c = (const unsigned char *)p; *c; c++)
        h = (h ^ *c) * 16777619u;
    h ^= (uint32_t)info->size * 2654435761u;
    h ^= (uint32_t)info->mtime * 40503u;
    outside_images += h;
}

bool tagcache_outside_images(uint32_t *sum)
{
    *sum = outside_images;
    return outside_images_valid;
}
#endif

/* The folders a walk is in, from where it started, by their first clusters.
   A folder is passed over at this depth, each one down holding one of the
   32 open folders, and as one of those it is in again: a damaged FAT can
   link a folder back to one above it, and the walk went round that loop
   until the path or the open folders ran out, adding the songs each time.
   The count can run inside the scan with its own 24: a folder it can't open
   then counts no songs, for the bar only. */
#define WALK_DEPTH_MAX 24
struct walk_trail {
    long cluster[WALK_DEPTH_MAX];
    int depth;
};
/* the scan's, and the count's, which can run in the middle of it */
static struct walk_trail scan_trail;
#ifndef __PCTOOL__
static struct walk_trail count_trail;
#endif
/* the folders the scan passed over, for its line in the log */
static int walk_too_deep, walk_loops;

/* at the folder the walk starts from, opened */
static void walk_start(struct walk_trail *t, DIR *dir)
{
    t->cluster[0] = dir_get_info(dir, NULL).firstcluster;
    t->depth = 1;
}

/* whether the walk goes into a folder of the one it is in, whose first
   cluster that is; if it does, it comes out with walk_leave() */
static bool walk_enter(struct walk_trail *t, long cluster)
{
    if (t->depth >= WALK_DEPTH_MAX)
    {
        if (t == &scan_trail)
            walk_too_deep++;
        return false;
    }
    /* 0 is a folder of no data, which reads as empty, or one not known */
    for (int i = 0; cluster && i < t->depth; i++)
    {
        if (t->cluster[i] == cluster)
        {
            if (t == &scan_trail)
                walk_loops++;
            return false;
        }
    }
    t->cluster[t->depth++] = cluster;
    return true;
}

static inline void walk_leave(struct walk_trail *t)
{
    t->depth--;
}

#ifdef TAGCACHE_FINGERPRINT
/* Whether the check's walk (check_dir() from the scan's roots, "/" being the
   volumes' roots) reads the file at path: each folder on the way down one it
   goes into, as deep as it goes, and the file's name one it reads */
static bool scan_walks_folder_of(const char *path)
{
    const char *rest = path;
#ifdef HAVE_MULTIVOLUME
    const int volume = path_strip_volume(path, &rest, false);
    /* on a volume the scan's roots have, as do_tagcache_build() makes
       them of "/": the simulator's in its volume-root mode alone */
    extern bool ns_volume_is_visible(int volume); /*rb_namespace.c*/
#ifdef SIMULATOR
    if (sim_root_is_volume())
#endif
    if (volume < 0 || volume >= NUM_VOLUMES || !ns_volume_is_visible(volume))
        return false;
#endif
    char prefix[MAX_PATH];
    int level = 0;
    for (const char *s = rest; *s == PATH_SEPCH; )
    {
        const char *name = s + 1;
        const char *end = strchr(name, PATH_SEPCH);
        const size_t len = end ? (size_t)(end - name) : strlen(name);
        if (!len || (name[0] == '.' && (len == 1 || (len == 2 && name[1] == '.')))
            || is_macos_name(name))
            return false;
        if (!end)
            return true;
        /* a folder, at level below the root: walk_enter()'s limit */
        if (++level >= WALK_DEPTH_MAX || (size_t)(end - path) >= sizeof(prefix))
            return false;
        memcpy(prefix, path, end - path);
        prefix[end - path] = '\0';
        if (!scan_enters(prefix, true))
            return false;
        s = end;
    }
    return false;
}
#endif

/* A sync's scan kept through a reset, as through USB: every so many new
   entries or seconds, its files on the disk with headers that count what
   they hold so far. The next boot's import commits them, as those of a scan
   USB cut short, and its scan passes over their songs. The Sort fields'
   first: a reset between the two leaves it covering more songs than the
   scan's file, never fewer, whose songs would keep no Sort fields. */
#if !defined(__PCTOOL__) && !defined(PLUGIN)
#define CHECKPOINT_ENTRIES 500
#define CHECKPOINT_TICKS (30 * HZ)
static int checkpoint_entries; /* at the last one */
static long checkpoint_tick;

/* A scan's file, its data written, on the disk with a header that counts
   it: the data first (scan_sync()), then the header. A reset between them
   leaves the header before, which counts less than the file holds, as
   readers take it. */
static bool checkpoint_file(int fd, const void *header, size_t size)
{
    return scan_sync(fd) && lseek(fd, 0, SEEK_SET) == 0
           && write(fd, header, size) == (ssize_t)size
           && fsync(fd) >= 0 && lseek(fd, 0, SEEK_END) > 0;
}

#ifdef TAGCACHE_SORT_FIELDS
/* the pairs so far on the disk, counted in the header (scan_checkpoint()) */
static bool sort_scan_checkpoint(void)
{
    return sort_scan_fd < 0
           || (sort_scan_flush()
               && checkpoint_file(sort_scan_fd, &sort_scan_header,
                                  sizeof(sort_scan_header)));
}
#endif

/* The scan adds again an entry the database has (replaced_note()): the
   commit deletes the old ones by their list, TAGCACHE_FILE_REPLACED, which
   counts none and is taken whole with any header. A list longer than a
   checkpoint's header counts would delete entries whose new ones it doesn't
   take, their statistics with them. So from the first one the scan makes no
   checkpoint, and the last one's header goes, on the disk before the list
   is: a reset then leaves a file the next boot drops, as before them. */
static bool scan_checkpoints_end(void)
{
    static const struct tagcache_header none;
    if (checkpoint_entries == 0)
        return true;
    checkpoint_entries = 0;
    return lseek(cachefd, 0, SEEK_SET) == 0
           && write(cachefd, &none, sizeof(none)) == sizeof(none)
           && scan_sync(cachefd) && lseek(cachefd, 0, SEEK_END) > 0;
}

static void scan_checkpoint(void)
{
    if (cachefd < 0 || import_phase != TAGCACHE_IMPORT_SCANNING || scan_failed
        || replaced_used || replaced_made
        || total_entry_count == checkpoint_entries
        || (total_entry_count - checkpoint_entries < CHECKPOINT_ENTRIES
            && TIME_BEFORE(current_tick, checkpoint_tick + CHECKPOINT_TICKS)))
        return;
    const struct tagcache_header header = {
        TAGCACHE_MAGIC, data_size, total_entry_count
    };
    if (
#ifdef TAGCACHE_SORT_FIELDS
        !sort_scan_checkpoint() ||
#endif
        !tagfile_wbuf_flush(cachefd)
        || !checkpoint_file(cachefd, &header, sizeof(header)))
    {
        scan_write_failed();
        return;
    }
    checkpoint_entries = total_entry_count;
    checkpoint_tick = current_tick;
}
#else
#define scan_checkpoint() do { } while (0)
#endif

static bool check_dir(const char *dirname, int add_files)
{
    int success = false;

    DIR *dir = opendir(dirname);
    if (!dir)
    {
        logf("tagcache: opendir(%s) failed", dirname);
        check_failed();
#ifdef HAVE_SYNCED_MENU_COVERS
        synced_failed_at(dirname, false);
#endif
        return false;
    }
    const bool root = scan_trail.depth == 0;
    if (root)
        walk_start(&scan_trail, dir);
#ifdef HAVE_SYNCED_MENU_COVERS
    /* Finder's folder, in a root's listing: a read error after it hides
       none of its songs */
    bool finder_met = false;
#endif

    /* check for a database.ignore and database.unignore; Finder's folders
       have none, and after a sync over USB, without the dircache yet,
       looking cost 11 ms a folder */
    int ignore = 0, unignore = 0;
#ifndef __PCTOOL__
    if (!itunesdb_synced_path(dirname))
#endif
        check_ignore(dirname, &ignore, &unignore);

    /* don't do anything if both ignore and unignore are there */
    if (ignore != unignore)
        add_files = unignore;

    /* Recursively scan the dir. */
    while (!scan_failed && !check_event_queue())
    {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (entry == NULL)
        {
            /* a read error ends the listing as its end does, but sets
               EIO (rbfs_readdir()): the entries after it unread. Not
               any errno: the simulator's host readdir() leaves ENOENT
               at the end */
            if (errno == EIO)
            {
                check_failed();
#ifdef HAVE_SYNCED_MENU_COVERS
                /* a root's, maybe with Finder's folder among the entries
                   after it */
                if (root ? !finder_met : finder_path(dirname))
                    synced_failed_add(dirname);
#endif
            }
            success = true;
            break;
        }

        if (is_dotdir_name(entry->d_name) || is_macos_name(entry->d_name))
            continue;

        struct dirinfo info = dir_get_info(dir, entry);
        size_t len = strlen(curpath);
        path_append(&curpath[len-1], PA_SEP_HARD, entry->d_name,
                    sizeof (curpath) - len);

        processed_dir_count++;
        if (info.attribute & ATTR_DIRECTORY)
        {
#ifndef SIMULATOR
            /* don't follow symlinks to dirs, but try to add it as a search root
             * this makes able to avoid looping in recursive symlinks */
            if (info.attribute & ATTR_LINK)
                add_search_root(curpath);
            else
#endif /* SIMULATOR */
            if (scan_enters(curpath, scan_outside)
                && walk_enter(&scan_trail, info.firstcluster))
            {
                check_dir(curpath, add_files);
                walk_leave(&scan_trail);
            }
#ifdef HAVE_SYNCED_MENU_COVERS
            if (root && finder_dir(curpath))
                finder_met = true;
#endif
        }
        else if (!add_files)
        {
#ifndef __PCTOOL__
            if (scan_outside)
                add_outside_image(curpath, &info);
#endif
        }
        /* nor a file of iPod_Control's own, beside its folders: it would be
           added at each import and removed by the check after it */
        else if (!ipod_control_private(curpath))
        {
#ifndef __PCTOOL__
            if (scan_outside)
                add_outside_image(curpath, &info);
#endif
            tc_stat.curentry = curpath;

            /* Add a new entry to the temporary db file. */
            add_tagcache(curpath, info.mtime, info.size);
            scan_checkpoint();
            /* the UI between them, as a tick goes by: the tags of hundreds
               read one after another, the scan's or the check's bar was
               drawn again only at the end */
            do_timed_yield();

            /* Wait until current path for debug screen is read and unset. */
            while (tc_stat.syncscreen && tc_stat.curentry != NULL)
                yield();

            tc_stat.curentry = NULL;
        }

        str_setlen(curpath, len);
    }

    closedir(dir);

    return success;
}

#ifndef __PCTOOL__
/* The songs in the folder at countpath and those in it, outside Finder's and
   as database.ignore leaves them, without their tags: in the dircache, in
   memory */
static char countpath[TAGCACHE_BUFSZ];
static int count_dir(bool add_files)
{
    int count = 0;
    DIR *dir = opendir(countpath);
    if (!dir)
        return 0;
    if (count_trail.depth == 0)
        walk_start(&count_trail, dir);
    int ignore, unignore;
    check_ignore(countpath, &ignore, &unignore);
    if (ignore != unignore)
        add_files = unignore;
    struct dirent *entry;
    while (!check_event_queue() && (entry = readdir(dir)) != NULL)
    {
        if (is_dotdir_name(entry->d_name) || is_macos_name(entry->d_name))
            continue;
        struct dirinfo info = dir_get_info(dir, entry);
        size_t len = strlen(countpath);
        path_append(&countpath[len-1], PA_SEP_HARD, entry->d_name,
                    sizeof (countpath) - len);
        if (info.attribute & ATTR_DIRECTORY)
        {
#ifndef SIMULATOR
            if (!(info.attribute & ATTR_LINK))
#endif
            if (!rockbox_dir(countpath) && !finder_dir(countpath)
                && !windows_bin(countpath)
                && walk_enter(&count_trail, info.firstcluster))
            {
                count += count_dir(add_files);
                walk_leave(&count_trail);
            }
        }
        else if (add_files && probe_file_format(countpath) != AFMT_UNKNOWN)
            count++;
        str_setlen(countpath, len);
        do_timed_yield();
    }
    closedir(dir);
    return count;
}

/* The songs outside Finder's folder, for a sync's bar, which goes by them and
   iTunesDB's: the folders walked to count them. The check's bar goes by its
   fingerprint's count instead (check_bar_plan()). */
static void count_outside(void)
{
    int songs = 0;
    for (struct search_roots_ll *r = scan_roots; r; r = r->next)
    {
        strmemccpy(countpath, r->path, sizeof(countpath));
        count_trail.depth = 0;
        if (dir_exists(countpath))
            songs += count_dir(true);
    }
    import_total += songs;
}
#endif /* !__PCTOOL__ */

void tagcache_screensync_event(void)
{
    tc_stat.curentry = NULL;
}

void tagcache_screensync_enable(bool state)
{
    tc_stat.syncscreen = state;
}

/* a scan stopped before it got through the files, as by USB: what it found
   waits in the temp file, and an import after it would take the files it
   didn't reach for ones Finder knows nothing of */
static bool scan_cut_short;

#if !defined(__PCTOOL__) && !defined(PLUGIN)
/* An import of songs: half a KB a song for the scan's file, the database's
   files or a quarter KB a song for the commit's, and the reserve */
static unsigned long import_need_kb(unsigned long songs)
{
    const unsigned long files_kb = db_files_kb(); /* opened once, not by MAX() */
    return songs / 2 + MAX(files_kb, songs / 4) + LIBRARY_RESERVE_KB;
}

static bool scan_room(void)
{
    return room_for(import_need_kb(MAX(import_total, 0)));
}

/* the next import's room, and that of the caches made after the covers, as
   Search's names (a quarter KB a song and 1 MB): else those took the import's */
unsigned long tagcache_caches_floor_kb(void)
{
    const unsigned long songs = db_file_size(TAGCACHE_FILE_MASTER)
                                / sizeof(struct index_entry);
    return import_need_kb(songs) + songs / 4 + 1024;
}
#endif

#ifndef __PCTOOL__
/* this is called by the database tool to not pull in global_settings */
static
#endif
void do_tagcache_build(const char *path[])
{
    struct tagcache_header header;
    bool ret;

    scan_cut_short = false;
    scan_failed = false;
#ifndef __PCTOOL__
    for (int tag = 0; tag < TAG_COUNT; tag++)
        retag_fds[tag] = -2;
#endif
#if !defined(__PCTOOL__) && defined(ITUNESDB_HAVE_ART)
    /* the songs of a scan before, which the covers were made of */
    itunesdb_scan_forget();
#endif
#ifdef TAGCACHE_READ_WATCH
    unreadable_known_load();
#endif
    str_setlen(curpath, 0);
    data_size = 0;
    total_entry_count = 0;
    processed_dir_count = 0;
    walk_too_deep = walk_loops = 0;
#if !defined(__PCTOOL__) && !defined(PLUGIN)
    checkpoint_entries = 0;
    checkpoint_tick = current_tick;
#endif

#ifdef HAVE_DIRCACHE
    dircache_wait();
#endif

    logf("updating tagcache");

    cachefd = open_db_fd(TAGCACHE_FILE_TEMP, O_RDONLY);
    if (cachefd >= 0)
    {
        logf("skipping, cache already waiting for commit");
        close(cachefd);
        cachefd = -1;
        /* scan skipped: keep the import, and the forget, from running */
        scan_cut_short = restoring();
        return ;
    }

    if (!restore_load())
    {
        scan_cut_short = true;
        return ;
    }
    if (!scan_outside && !open_scan_temp())
    {
        scan_cut_short = true;
        restore_free();
        return ;
    }

    filenametag_fd = open_tag_fd(&header, tag_filename, false);
#ifndef __PCTOOL__
    /* the songs it has read once for their compilation marks, unless a
       whole scan has; a database made anew has them all from their tags */
    compilations_due = filenametag_fd >= 0
                       && !db_file_exists(TAGCACHE_FILE_COMPILATIONS);
    compilations_found = 0;
    /* and for their explicit marks and copyrights */
    advisories_due = filenametag_fd >= 0
                     && !db_file_exists(TAGCACHE_FILE_ADVISORIES);
    advisories_lost = false;
    /* and the compilations' songs for their album artists */
    albumartists = (typeof(albumartists)){
        .due = filenametag_fd >= 0
               && !db_file_exists(TAGCACHE_FILE_ALBUMARTISTS),
    };
#if defined(HAVE_TC_RAMCACHE) && defined(HAVE_DIRCACHE)
    /* as after a sync over USB: a table of the filename file took a second
       to make for 6800 songs, for nothing */
    build_names_in_ram = tc_stat.ramcache && ram_names_handle > 0
                         && global_settings.tagcache_ram == TAGCACHE_RAM_ON;
#endif
    if (filenametag_fd >= 0 && !build_names_in_ram)
    {
        struct master_header mh;
        load_build_names(filenametag_fd, header.entry_count);
        build_masterfd = open_master_fd(&mh, false);
    }
#endif

    cpu_boost(true);

    logf("Scanning files...");
    /* Scan for new files. */
    ret = true;

    if (path[0] == NULL)
    {
        logf("tagcache path empty, skipping...");
        goto commit;
    }

    roots_ll[0].path = path[0];
    roots_ll[0].next = NULL;

#if defined(HAVE_MULTIVOLUME) && !defined(__PCTOOL__) && !defined(APPLICATION)
    extern bool ns_volume_is_visible(int volume); /*rb_namespace.c*/
    /* i is for the path vector, j for the roots_ll array */
    int i = 1, j = 1;
    bool added = false;
#ifdef SIMULATOR
    /* "/" kept as it is, as the simulator's root is, but in its volume-root
       mode, where the roots are the iPod's (filesystem-sim.c) */
    added = !sim_root_is_volume();
#endif
    char volnamebuf[NUM_VOLUMES][VOL_MAX_LEN + 1];
    /* we can just parse the root directory ('/') and get to any mounted
    * volume but we can also enumerate a volume in the root directory
    * when this occurs it leads to multiple entries since the files can
    * be reached through multiple paths ex, /Foo could also be /SD1/Foo
    * we used to hide the volume that was mapped but then when you switch
    * from the sd to the internal the paths don't map to the right volume
    * instead we will attempt to rewrite the root with any non-hidden volumes
    * failing that just leave the paths alone */
#ifdef SIMULATOR
    if (!added)
#endif
    if (!strcmp(PATH_ROOTSTR, path[0]))
    {
        i = 0;
        j = 0;
    }
    /* path can be skipped , but root_ll entries can't */
    for(; path[i] && j < MAX_STATIC_ROOTS; i++)
    {
        /* check if the link target is inside of an existing search root
         * don't add if target is inside, we'll scan it later */
        if (!added && !strcmp(PATH_ROOTSTR, path[i]))
        {
            for (int v = 0; v < NUM_VOLUMES; v++)
            {
                if (ns_volume_is_visible(v))
                {
                    make_volume_root(v, volnamebuf[v]);
                    roots_ll[j].path = volnamebuf[v];
                    if (j > 0)
                        roots_ll[j-1].next = &roots_ll[j];
                    j++;
                    added = true;
                }
            }
            if(!added)
                j = 1;
            added = true;
            continue;
        }
#else
    /* i is for the path vector, j for the roots_ll array
     * path can be skipped , but root_ll entries can't */
    for(int i = 1, j = 1; path[i] && j < MAX_STATIC_ROOTS; i++)
    {
#endif /*def HAVE_MULTIVOLUME*/
        if (search_root_exists(path[i])) /* skip this path */
            continue;

        roots_ll[j].path = path[i];
        roots_ll[j-1].next = &roots_ll[j];
        j++;
    }

    struct search_roots_ll * this;
#ifndef __PCTOOL__
    /* for count_outside() */
    scan_roots = &roots_ll[0];
    /* before the walk, which can take Finder's folder first */
    if (import_phase == TAGCACHE_IMPORT_SCANNING)
    {
        count_outside();
#ifndef PLUGIN
        if (!scan_room())
        {
            scan_failed = true;
            ret = false;
        }
#endif
    }
#endif
    /* check_dir might add new roots */
    for(this = &roots_ll[0]; this; this = this->next)
    {
        logf("Search root %s", this->path);
        strmemccpy(curpath, this->path, sizeof(curpath));
        scan_trail.depth = 0;

        if (ret)
        {
            if (dir_exists(this->path))
                ret = check_dir(this->path, true);
            else
                logf("Dir not found %s", this->path);
        }
    }
    free_search_roots(&roots_ll[0]);
    if (walk_too_deep || walk_loops)
    {
        logf("scan passed over %d folders too deep, %d in a loop",
             walk_too_deep, walk_loops);
        health_note("library scan: folders passed over: %d at depth %d, %d"
                    " looping back", walk_too_deep, WALK_DEPTH_MAX,
                    walk_loops);
    }
#ifndef __PCTOOL__
    scan_roots = NULL;
    /* the check's bar past the walk's last read, and to the walk's end where
       it met fewer songs or reads than planned (check_bar_plan()): Checking
       Sideloaded Songs' own bar ends whole there, not short of it */
    check_bar_step(0);
    if (scan_outside && ret)
        import_done = MAX(import_done, check_synced_at);
    /* the images' sum of the whole walk only */
    if (scan_outside && ret)
        outside_images_valid = true;
    /* Every song read once for its mark: noted for good, by a walk that went
       through. Those marked count in the lists now, also without a commit */
    if (ret && !db_file_exists(TAGCACHE_FILE_COMPILATIONS))
    {
        const int fd = open_db_fd(TAGCACHE_FILE_COMPILATIONS,
                                  O_WRONLY | O_CREAT | O_TRUNC);
        if (fd >= 0)
            close(fd);
    }
    compilations_due = false;
    /* The copyrights the scan read into their file, those of a scan cut
       short kept for the next one's end. Notes lost, whose songs no scan
       would read again, have every song's tags read once more, as their
       explicit marks were (advisories_due) */
    album_copyright_scan_close();
    const int merged = ret ? album_copyright_scan_merge() : 0;
    if (merged < 0)
        remove_db_file(TAGCACHE_FILE_ADVISORIES);
    else if (ret && !advisories_lost
             && !db_file_exists(TAGCACHE_FILE_ADVISORIES))
    {
        const int fd = open_db_fd(TAGCACHE_FILE_ADVISORIES,
                                  O_WRONLY | O_CREAT | O_TRUNC);
        if (fd >= 0)
            close(fd);
    }
    advisories_due = false;
    if (ret && !albumartists.lost
        && !db_file_exists(TAGCACHE_FILE_ALBUMARTISTS))
    {
        const int fd = open_db_fd(TAGCACHE_FILE_ALBUMARTISTS,
                                  O_WRONLY | O_CREAT | O_TRUNC);
        if (fd >= 0)
            close(fd);
    }
    albumartists.due = false;
#ifdef HAVE_TC_RAMCACHE
    if (compilations_found > 0 || albumartists.found > 0)
    {
        music_names_make();
        states_generation++;
    }
#endif
    /* the commit can have the memory */
    itunesdb_forget_metadata();
#endif

commit:
    restore_free();
#ifdef TAGCACHE_SORT_FIELDS
    sort_scan_close();
#endif
    if (cachefd >= 0)
    {
        /* Write the header, after its data and the list of the entries it
           replaces, each on the disk before it is one to commit; the close
           syncs it. Not after a failed write, as of the Sort fields' file,
           whose songs it would count: the last checkpoint's stays until the
           files are removed. */
        if (!scan_failed
            && (!tagfile_wbuf_flush(cachefd)
#ifndef __PCTOOL__
                || !replaced_flush()
#endif
                || !scan_sync(cachefd)))
            scan_write_failed();
        if (!scan_failed)
        {
            header.magic = TAGCACHE_MAGIC;
            header.datasize = data_size;
            header.entry_count = total_entry_count;
            lseek(cachefd, 0, SEEK_SET);
            if (write(cachefd, &header, sizeof(struct tagcache_header))
                != sizeof(struct tagcache_header))
                scan_write_failed();
        }
        close(cachefd);
        cachefd = -1;
        /* The check's, cut short as by USB or switching off, isn't left: the
           next boot asked whether to commit it. The next check finds them
           again. */
        if (!ret && scan_outside)
            remove_scan_files();
    }
    if (scan_failed)
    {
        remove_scan_files();
        ret = false;
    }

    if (filenametag_fd >= 0)
    {
        close(filenametag_fd);
        filenametag_fd = -1;
    }
#ifndef __PCTOOL__
    free_build_names();
    /* before the commit writes the files anew */
    retag_fds_close();
#endif

    if (!ret)
    {
        logf("Aborted.");
        scan_cut_short = true;
        cpu_boost(false);
        return ;
    }

    /* Commit changes to the database. */
#ifdef __PCTOOL__
    allocate_tempbuf();
#endif
    /* the check outside Finder's folder shows a screen only for a change */
    if (import_phase == TAGCACHE_IMPORT_SCANNING
        || (import_phase == TAGCACHE_IMPORT_CHECKING && total_entry_count > 0))
        set_import_phase(TAGCACHE_IMPORT_SAVING);
    if (scan_outside && total_entry_count == 0)
        ; /* none new, and no file made for them */
    else if (commit())
    {
        logf("tagcache built!");
    }
#ifdef __PCTOOL__
    free_tempbuf();
#endif

#ifdef HAVE_TC_RAMCACHE
    if (tcramcache.hdr)
    {
        /* Import runtime statistics if we just initialized the db. */
        if (current_tcmh.serial == 0)
        {
#ifndef __PCTOOL__
            changelog_posted = true;
#endif
            queue_post(&tagcache_queue, Q_IMPORT_CHANGELOG, 0);
        }
    }
#endif

    cpu_boost(false);
}

#ifndef __PCTOOL__
void tagcache_build(void)
{
    char *vect[MAX_STATIC_ROOTS + 1]; /* +1 to ensure NULL sentinel */
    char str[sizeof(global_settings.tagcache_scan_paths)];
    strmemccpy(str, global_settings.tagcache_scan_paths, sizeof(str));

    int res = split_string(str, ':', vect, MAX_STATIC_ROOTS);
    vect[res] = NULL;

    do_tagcache_build((const char**)vect);
}
#endif /* __PCTOOL__ */

#ifdef HAVE_TC_RAMCACHE
enum {
    RAMCACHE_ROOM_ALL,
    RAMCACHE_ROOM_NO_PATHS,     /* the files' names, their paths from the dircache */
    RAMCACHE_ROOM_NO_NAMES,
    RAMCACHE_ROOM_NONE
};

#ifdef LIBRARY_ROOMS
/* At a load with no music, whether what is free (ramcache_free()) leaves
   what ramcache_leaves() keeps with the names and paths taken again, with
   the names alone, with neither, or not even with the database's own
   memory. The lists' library room comes before the paths, where it's
   beside the names, the tables' margin open to it: else the lists keep
   their setting's, the paths before them */
static int ramcache_room(void)
{
    const long avail = ramcache_free();
    if (avail < 0) /* as before: the names only from what is free */
        return RAMCACHE_ROOM_ALL;
    const long entries = current_tcmh.tch.entry_count;
    const size_t leaves = ramcache_leaves(entries);
    const size_t names = ram_names_room(entries);
    const size_t table = ram_table_room(entries);
    const size_t lists = lists_library_more();
    const bool no_paths = (size_t)avail >= leaves + table;
    const size_t beside = no_paths && (size_t)avail + LATER_MARGIN
                                      >= leaves + table + lists ? lists : 0;
    if ((size_t)avail >= leaves + names + beside)
        return RAMCACHE_ROOM_ALL;
    const int room = no_paths ? RAMCACHE_ROOM_NO_PATHS
                   : (size_t)avail >= leaves ? RAMCACHE_ROOM_NO_NAMES
                   : RAMCACHE_ROOM_NONE;
    static const char *const what[] = {
        [RAMCACHE_ROOM_NO_PATHS] = "the database's paths left out of memory",
        [RAMCACHE_ROOM_NO_NAMES] = "the database's paths and names left out"
                                   " of memory",
        [RAMCACHE_ROOM_NONE]     = "the database kept on the disk",
    };
    const size_t wanted = room == RAMCACHE_ROOM_NO_PATHS
                          ? leaves + names + beside
                        : room == RAMCACHE_ROOM_NO_NAMES ? leaves + table
                        : leaves;
    health_note("library: %s%s, for want of %lu KB of %lu KB free", what[room],
                room == RAMCACHE_ROOM_NO_PATHS && beside
                ? " for the lists' library room" : "",
                (unsigned long)((wanted - avail) / 1024),
                (unsigned long)(avail / 1024));
    return room;
}
#endif /* LIBRARY_ROOMS */

static void load_ramcache(void)
{
    if (!tcramcache.hdr)
        return ;

    cpu_boost(true);
    /* not under a search or a hold, as commit() waits for them: a search of
       the cache in memory reads it without looking again, and the load
       writes it over. No yield between the wait and the switch below. */
    while (write_lock)
        sleep(1);
    /* not searched while it loads again, as after an update that found
       nothing new, which left it as it was: its names were gone meanwhile */
    tc_stat.ramcache = false;
    ramcache_generation++;
    /* the kinds made anew, without the albums' marks */
    compilation_albums = false;

#ifdef LIBRARY_ROOMS
    const int room = ramcache_room();
    if (room == RAMCACHE_ROOM_NONE)
    {
        /* its memory given back, the database searched on the disk as with
           the setting off, not switched off as after a failed load */
        free_ram_names();
        free_ramcache();
        song_count = -1; /* counted on the disk */
        entries_changed();
        cpu_boost(false);
        return;
    }
#else
    const int room = RAMCACHE_ROOM_ALL;
#endif
#ifndef __PCTOOL__
    /* taken before the load, which keeps the cache from moving */
    if (room == RAMCACHE_ROOM_ALL || room == RAMCACHE_ROOM_NO_PATHS)
        ram_names_alloc(current_tcmh.tch.entry_count, ram_paths_needed(),
                        room == RAMCACHE_ROOM_ALL);
    else
        free_ram_names();
#else
    (void)room;
#endif

    /* At first we should load the cache (if exists). It's searched once its
       paths are in order: their sort lets other threads go, and a track
       looked up meanwhile was found in none of them, its play not counted */
    load_cut_short = false;
    /* timed as Updating Library shows it (load_times) */
    const bool timed = import_phase == TAGCACHE_IMPORT_LOADING
                       || import_phase == TAGCACHE_IMPORT_PLAYLISTS;
    const long start = current_tick;
    const bool loaded = load_tagcache();
    const long tags_end = current_tick;

#ifndef __PCTOOL__
    if (loaded && ram_names_handle > 0 && !ram_names_overflow)
    {
        struct path_name *names = core_get_data_pinned(ram_names_handle);
        /* their places, in the mtime they don't use */
        for (long i = 0; i < ram_names_count; i++)
            names[i].mtime = i;
        sort_names_hash(names, ram_names_count);
        if (!sort_names_hash_distinct(names, ram_names_count))
        {
            sort_names_place(names, ram_names_count);
            qsort_yielding(names, ram_names_count, sizeof(*names),
                           cmp_path_name);
        }
        core_put_data_pinned(names);
    }
    else
        free_ram_names();
#endif
    tc_stat.ramcache = loaded;
#ifdef TAGCACHE_COMPACT
    if (loaded)
    {
        long dead = 0;
        for (long i = 0; i < current_tcmh.tch.entry_count; i++)
        {
            if (tcramcache.hdr->indices[i].flag & FLAG_DELETED)
                dead++;
        }
        dead_entries = dead;
    }
#endif
    entries_changed();
    music_names_make();
    song_count = -1; /* counted again, by the kinds now in memory or without */
    if (timed)
    {
        load_times.tags += tags_end - start;
        load_times.sort += current_tick - tags_end;
        load_times.loads++;
    }

    /* Stopped by USB, as on connecting the iPod just after it started, it is
       loaded again once idle: taken for a failure, the database was off until
       the next boot, and the songs copied over USB went unchecked */
    if (!tc_stat.ramcache && !load_cut_short)
    {
        /* If loading failed, it must indicate some problem with the db
         * so disable it entirely to prevent further issues. */
        tc_stat.ready = false;
        tcramcache.hdr = NULL;
        int handle = tcramcache.handle;
        tcramcache.handle = 0;
        /* or the next commit borrows the freed buffer and panics */
        tc_stat.ramcache_allocated = 0;
        ram_kinds_count = 0;
    music_names_room = 0;
        core_free(handle);
    }

    cpu_boost(false);
}

/* The cache is allocated at boot for the database as it was. When a commit
   has made the database larger than that, loading it fails and switches
   the database off until the next boot, so allocate it anew first. */
static void reallocate_ramcache(void)
{
    if (!global_settings.tagcache_ram)
        return;
    tc_stat.ramcache = false;
    ramcache_generation++;
    if (tcramcache.handle > 0)
    {
        int handle = tcramcache.handle;
        tcramcache.hdr = NULL;
        tcramcache.handle = 0;
        tc_stat.ramcache_allocated = 0;
        core_free(handle);
    }
    allocate_tagcache();
}

void tagcache_unload_ramcache(void)
{
    tc_stat.ramcache = false;
    song_count = -1;
#ifndef __PCTOOL__
    free_ram_names();
#endif
    /* Just to make sure there is no statefile present. */
    // remove_db_file(TAGCACHE_STATEFILE);
}
#endif /* HAVE_TC_RAMCACHE */

#ifndef __PCTOOL__

/*
 * db_file_exists is noinline to minimize stack usage
 */
static bool NO_INLINE db_file_exists(const char* filename)
{
    char buf[MAX_PATH];

    snprintf(buf, sizeof(buf), "%s/%s", tc_stat.db_path, filename);

    return file_exists(buf);
}

/* Updates the database from the files, also when the commit had to wait
   for a buffer, and loads it into the cache again at its new size. False
   when the scan was cut short: its part waits for the next try. */
/* the database in memory again after a commit, which unloads it */
static void reload_after_commit(void)
{
#ifdef HAVE_TC_RAMCACHE
    if (!tc_stat.ramcache)
    {
        reallocate_ramcache();
        load_ramcache();
    }
#endif
}

/* Whether the tag files are sorted otherwise than by these rules and the Sort
   fields Finder's songs have now: by an older firmware, by the commit's
   plugin, before a sync changed the Sort fields, for a menu language with
   other alphabets first, or with Use Sort Fields set otherwise. Off, Finder's
   Sort fields changed by a sync don't count: the names go without them. At
   boot, from the order's mark and two headers. */
static bool order_stale(void)
{
    struct master_header mh;
    int fd = open_master_fd(&mh, false);
    if (fd < 0)
        return false; /* none: the first commit sorts it */
    close(fd);
    struct order_mark mark;
    fd = open_db_fd(TAGCACHE_FILE_ORDER, O_RDONLY);
    if (fd < 0)
        return true;
    /* with Quick Scroll's letters after it */
    const bool read_whole = read(fd, &mark, sizeof(mark)) == sizeof(mark)
        && ffilesize(fd) == (off_t)(sizeof(mark) + sizeof(initials));
    close(fd);
    const bool fields = sort_fields_wanted();
    return !read_whole || mark.magic != ORDER_MAGIC
           || mark.rules != ORDER_RULES(language_first(), fields)
           || mark.commitid != mh.commitid
           || (fields && mark.finder != finder_sort_crc());
}

/* A commit of every tag file and no new entries, under the import's screen:
   an empty file of new entries, unless one waits with some. False if it
   couldn't be begun. */
static bool commit_anew(void)
{
    const bool made = !db_file_exists(TAGCACHE_FILE_TEMP);
    if (made)
    {
        const struct tagcache_header none = { TAGCACHE_MAGIC, 0, 0 };
        int fd = open_db_fd(TAGCACHE_FILE_TEMP, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0)
            return false;
        const bool ok = write(fd, &none, sizeof(none)) == sizeof(none);
        if (close(fd) < 0 || !ok)
        {
            remove_db_file(TAGCACHE_FILE_TEMP);
            return false;
        }
    }
    const int phase = import_phase;
    set_import_phase(TAGCACHE_IMPORT_SAVING);
    commit_resorting = true;
    allocate_tempbuf();
    commit();
    free_tempbuf();
    commit_resorting = false;
    /* A commit that didn't go through, as for want of memory, leaves the
       file: waiting, it would have every scan skipped, and the boot ask
       whether to commit it. What it was for is tried again next time. */
    if (made)
        remove_db_file(TAGCACHE_FILE_TEMP);
    set_import_phase(phase);
    return true;
}

/* The database sorted again if it's stale, by a commit of no new entries but
   of every tag file, under the import's screen: once at the first boot after
   an update, after a sync that changed Sort fields, once the menu language
   has other alphabets first, and once Use Sort Fields is changed. Its new
   commit id has the caches made from it made again, as after a sync. True
   once sorted. */
static bool resort_if_stale(void)
{
    if (!order_stale())
        return false;
    logf("sorting the database again");
    return commit_anew() && !order_stale();
}

#ifdef TAGCACHE_COMPACT
/* the master's deleted entries, read from the disk, and its header */
static long count_dead_disk(struct master_header *mh)
{
    const int fd = open_master_fd(mh, false);
    if (fd < 0)
        return -1;
    struct index_entry *idx = (struct index_entry *)tagr_buf;
    const long per_read = sizeof(tagr_buf) / sizeof(*idx);
    long dead = 0;
    for (long i = 0; i < mh->tch.entry_count && dead >= 0; i += per_read)
    {
        const long n = MIN(per_read, mh->tch.entry_count - i);
        if (read_index_entries(fd, idx, n) != (ssize_t)(n * sizeof(*idx)))
            dead = -1;
        for (long k = 0; k < n && dead >= 0; k++)
        {
            if (idx[k].flag & FLAG_DELETED)
                dead++;
        }
        yield();
    }
    close(fd);
    return dead;
}

/* The deleted entries of the master as it is now, from memory if counted
   since the boot, else from the count the mark keeps for its commit id, else
   from the disk; and the mark written again if it differs. -1 for none. */
static long dead_now(struct master_header *mh)
{
    const int fd = open_master_fd(mh, false);
    if (fd < 0)
        return -1;
    close(fd);
    if (dead_entries < 0)
    {
        struct dead_mark m;
        const int mfd = open_db_fd(TAGCACHE_FILE_DEAD, O_RDONLY);
        if (mfd >= 0)
        {
            if (read(mfd, &m, sizeof(m)) == sizeof(m)
                && m.magic == TAGCACHE_MAGIC && m.commitid == mh->commitid
                && m.entries == mh->tch.entry_count)
            {
                dead_entries = m.dead;
                dead_written = m;
                if (m.refused)
                    compact_refused = m.commitid;
            }
            close(mfd);
        }
    }
    if (dead_entries < 0)
        dead_entries = count_dead_disk(mh);
    dead_mark_write(mh->commitid, mh->tch.entry_count);
    return dead_entries;
}

/* at the boot, before the thread's start, which leaves them out */
static bool compact_boot_due(void)
{
    struct master_header mh;
    return dead_now(&mh) > 0 && mh.commitid != compact_refused;
}

/* The deleted entries left out by a commit of no new entries, under
   Updating Library's Saving step; not with a scan's file waiting, whose
   commit leaves them out. True once committed so, the database to be loaded
   again. *begun, if not NULL: a commit begun, which unloads the database
   from memory, whatever came of it. */
static bool compact_if_due(bool *begun)
{
    struct master_header mh;
    const long dead = dead_now(&mh);
    if (begun)
        *begun = false;
    if (dead <= 0 || db_file_exists(TAGCACHE_FILE_TEMP)
        || mh.commitid == compact_refused)
        return false;
    logf("leaving out %ld deleted entries", dead);
    const int32_t from = tagcache_get_commitid();
    const bool made = commit_anew();
    if (begun)
        *begun = made;
    if (made && tagcache_get_commitid() != from)
        itunesdb_imported_recommitted(from, tagcache_get_commitid());
    return made && dead_entries == 0;
}

/* compact_if_due(), and the database in memory again under Loading Library,
   as after the boot's sort: after any commit begun, also one that kept the
   entries (compact_names_whole()) or failed */
static void compact_and_reload(void)
{
    bool begun;
    compact_if_due(&begun);
    if (!begun)
        return;
    const int phase = import_phase;
    set_import_phase(TAGCACHE_IMPORT_LOADING);
    reload_after_commit();
    set_import_phase(phase);
}
#endif /* TAGCACHE_COMPACT */

/* the entries of the scan's file waiting for a commit, -1 for none: 0 for
   an empty one, or one cut short before its header was written */
static long temp_entries(void)
{
    struct tagcache_header h;
    int fd = open_db_fd(TAGCACHE_FILE_TEMP, O_RDONLY);
    if (fd < 0)
        return -1;
    const bool whole = read(fd, &h, sizeof(h)) == sizeof(h)
                       && h.magic == TAGCACHE_MAGIC;
    close(fd);
    return whole ? h.entry_count : 0;
}

#ifdef TAGCACHE_FINGERPRINT
/* The library check's fingerprint. The check after a boot or USB
   (Q_CHECK_OUTSIDE) is skipped when a fingerprint of exactly what it reads is
   the one saved after the last check that went through, the database then as
   the files were; any doubt has it run. Three FNV-1a sums, each in the order
   its walk meets things, so a folder listed in another order costs a check:
   - outside: the check's walk (check_dir()) from the scan's roots, going
     into the folders it goes into (scan_enters(), not the names of "." and
     ".." nor macOS's) and no deeper than it goes; each of them by its depth
     and name, and each file it reads by its depth, name, size and FAT write
     date and time: the songs (probe_file_format()), the images it sums as
     covers (outside_image()), database.ignore and database.unignore; in
     ignored folders too, whose images it sums.
   - finder: all of Finder's folder (ITUNESDB_MUSIC_DIR), whose files
     check_synced_files() looks for, by the same.
   - identity: this firmware, as another may read the songs' tags otherwise
     (the songs remembered as unreadable and the scan's list of files left out
     go by UNREADABLE_PARSERS instead), the menu language's first alphabets
     and Use Sort Fields (order_stale()), the database's commit id, entries
     and data size, and the size and FAT time of each of its files but those
     of the statistics and the dumps, of Finder's Sort fields and of iTunesDB,
     whose records the scan compares the songs outside Finder's folder with
     (retag_differs()). Without those two, which every sync changes (Finder
     writes iTunesDB, its import the Sort fields), it is the core one, kept
     apart.
   An import whose iTunesDB lists the last import's songs with their tags
   goes by it too (import_unchanged()): saved after an import of the same
   songs (FP_AFTER_IMPORT, by the sum of their paths), with the files' sums
   and the core identity unchanged since, it says the import's scan and
   passes would find nothing, and they are left out.
   Read from the dircache in memory alone, nothing allocated; the simulator,
   which has none, reads its host's folders. The check runs if the scan's or
   the database's folder was set by hand, the dircache isn't ready whole, a
   folder isn't cached whole or the cache changes under the walk, a folder is
   as deep as the check passes over, work is pending (a restore, a scan's file
   or a commit waiting, no room, the database or all its paths not in memory,
   an import due again), or none was saved. Saved, with the images' sum the
   check found (outside_images), only by a check that went through, or by an
   import that needed none (fp_check_end()); kept in FP_FILE, read once at
   boot, with the keys of the unreadable songs that check left out after it
   (unreadable_key()), which the decision to skip doesn't read. */
#define FP_FILE    ROCKBOX_DIR "/library_check.dat"
#define FP_MAGIC   0x50465752 /* "RWFP" */
/* 2: the unreadable songs; 3: by the bytes their parse read, not all;
   4: the core identity, and the import's songs; 5: each unreadable song's
   size, time and firmware; 6: each by its key alone, of any firmware, none
   read again. A record of another version is none: the next check runs and
   saves this one, its unreadable songs parsed once. */
#define FP_VERSION 6
/* saved by the check after an import whose scan left none of Finder's songs
   out by a failure, a folder passed over or want of memory (fp_chain_due()),
   or after one that needed none (fp_import_end()): the database then had
   every song of that import's iTunesDB the scan could add, by its path,
   whose file is there */
#define FP_AFTER_IMPORT 0x1
struct fp_record
{
    uint32_t magic;
    uint32_t version;
    uint64_t outside, finder, identity;
    uint64_t core;     /* the identity but for iTunesDB and the Sort fields */
    uint64_t songs;    /* itunesdb_songs_sum() of that import, for its flag */
    uint32_t images;   /* the images' sum the check found */
    uint32_t files;    /* the files summed, for the log */
    /* the unreadable songs' keys listed after it in FP_FILE, at most
       UNREADABLE_MAX, and crc_32() of that list */
    uint32_t unreadable, unreadable_crc;
    uint32_t flags;    /* FP_AFTER_IMPORT */
    uint32_t crc;      /* crc_32() of the fields before it */
};
static struct fp_record fp_saved;
static bool fp_saved_valid;
static bool fp_saved_other; /* the one read at boot of another format */
/* the files' sums the check running began with, saved with the identity at
   its end if it goes through */
static struct fp_record fp_pending;
static bool fp_pending_valid;
/* and the songs its walk met outside Finder's folder, as count_dir() counts
   them; -1 where it can't tell */
static int fp_pending_songs;
/* the check follows an import, and is saved with FP_AFTER_IMPORT */
static bool fp_pending_after_import;

/* the walks; the files of the import, apart from the rest of the identity,
   after the one tagcache_folder_sum() sums by, which the car's table keeps */
enum { FP_OUTSIDE, FP_FINDER, FP_DATABASE, FP_ITUNES, FP_TAKE, FP_IMPORTED };

struct fp_sum
{
    uint64_t h;
    uint32_t files;
    /* FP_OUTSIDE's songs, and whether a database.ignore or .unignore was
       met, by which count_dir() leaves songs out */
    int songs;
    bool ignores;
    const char *doubt;  /* why it can't stand for the check, NULL if it can */
    /* FP_TAKE's: what of each entry is summed (tagcache_folder_sum()) */
    int (*take)(const char *name, bool folder, int depth);
};

struct fp_info
{
    unsigned int attr;
    uint32_t size;
    uint32_t time;     /* the FAT date over its time; the simulator's mtime */
};

static void fp_sum_init(struct fp_sum *s)
{
    s->h = 0xcbf29ce484222325ull;
    s->files = 0;
    s->songs = 0;
    s->ignores = false;
    s->doubt = NULL;
    s->take = NULL;
}

static void fp_add(struct fp_sum *s, const void *data, size_t len)
{
    const unsigned char *p = data;
    for (size_t i = 0; i < len; i++)
        s->h = (s->h ^ p[i]) * 0x100000001b3ull;
}

static void fp_add_u32(struct fp_sum *s, uint32_t v)
{
    fp_add(s, &v, sizeof(v));
}

static void fp_add_name(struct fp_sum *s, const char *name)
{
    fp_add(s, name, strlen(name) + 1);
}

/* An entry the walk met: summed if the check reads it; true for a folder to
   go into, as the check goes into it */
static bool fp_entry(struct fp_sum *s, int mode, int depth, const char *path,
                     const char *name, const struct fp_info *info)
{
    const bool folder = info->attr & ATTR_DIRECTORY;
    int took = TAGCACHE_SUM_ENTER;
    if (is_dotdir_name(name))
        return false;
    switch (mode)
    {
        case FP_OUTSIDE:
            if (is_macos_name(name))
                return false;
            if (folder)
            {
                if (!scan_enters(path, true))
                    return false;
                /* where walk_enter() stops it, as a damaged FAT's loop
                   meets that too */
                if (depth + 1 >= WALK_DEPTH_MAX)
                {
                    s->doubt = "a folder deeper than the check goes";
                    return false;
                }
                break;
            }
            if (probe_file_format(name) != AFMT_UNKNOWN)
                s->songs++;
            else if (!strcasecmp(name, "database.ignore")
                     || !strcasecmp(name, "database.unignore"))
                s->ignores = true;
            else if (!outside_image(path))
                return false;
            break;
        case FP_FINDER:
            break;
        case FP_DATABASE:
            /* its files, those of the statistics and the dumps aside, which
               change without a commit; a scan's file waiting is work the
               check does first */
            if (folder)
                return false;
            if (!strcasecmp(name, TAGCACHE_FILE_TEMP))
                s->doubt = "a scan's file waits for its commit";
            if (strncasecmp(name, "database_", 9)
                || !strcasecmp(name, TAGCACHE_FILE_MASTER)
                || !strcasecmp(name, TAGCACHE_FILE_CHANGELOG)
                || !strcasecmp(name, TAGCACHE_STATEFILE)
#ifdef SIMULATOR
                || !strcasecmp(name, SCAN_MARK_SIM_FILE)
#endif
                )
                return false;
            break;
        case FP_ITUNES:
            if (folder || strcasecmp(name, "iTunesDB"))
                return false;
            break;
        case FP_IMPORTED:
            /* Finder's Sort fields, which every import writes again */
            if (folder || strcasecmp(name, "itunesdb_sort.dat"))
                return false;
            break;
        case FP_TAKE:
            took = s->take(name, folder, depth);
            if (took == TAGCACHE_SUM_SKIP)
                return false;
            break;
    }
    fp_add_u32(s, depth);
    fp_add_name(s, name);
    fp_add_u32(s, folder);
    if (!folder)
    {
        /* a folder's time isn't read, and changes as the Mac goes into it */
        fp_add_u32(s, info->size);
        fp_add_u32(s, info->time);
        if (mode == FP_OUTSIDE || mode == FP_FINDER)
            s->files++;
    }
    return folder && mode != FP_DATABASE && took == TAGCACHE_SUM_ENTER;
}

#ifndef HAVE_DIRCACHE
/* the simulator's: its host's folders, as its scan reads them */
static bool fp_walk_dir(struct fp_sum *s, int mode, char *path, size_t len,
                        int depth)
{
    DIR *dir = opendir(len ? path : PATH_ROOTSTR);
    if (!dir)
    {
        if (depth > 0)
            s->doubt = "a folder not read";
        return depth == 0;
    }
    struct dirent *entry;
    while (!s->doubt && (entry = readdir(dir)) != NULL)
    {
        const struct dirinfo dinfo = dir_get_info(dir, entry);
        const size_t nlen = strlen(entry->d_name);
        if (len + 1 + nlen >= MAX_PATH)
        {
            s->doubt = "a path too long";
            break;
        }
        path[len] = PATH_SEPCH;
        memcpy(path + len + 1, entry->d_name, nlen + 1);
        const struct fp_info info = {
            dinfo.attribute, dinfo.size, (uint32_t)dinfo.mtime
        };
        if (fp_entry(s, mode, depth, path, entry->d_name, &info))
            fp_walk_dir(s, mode, path, len + 1 + nlen, depth + 1);
    }
    closedir(dir);
    return !s->doubt;
}
#endif

/* The walk of the folder top and those in it the entries say to go into;
   none there is summed as none. False for a doubt, which s says */
static bool fp_walk(struct fp_sum *s, int mode, const char *top)
{
    char path[MAX_PATH];
    size_t len = strlen(top);
    if (len && top[len - 1] == PATH_SEPCH)
        len--;
    if (len >= sizeof(path))
    {
        s->doubt = "a path too long";
        return false;
    }
    memcpy(path, top, len);
    path[len] = '\0';
    /* where each walk begins, as a folder at its start would be one deeper */
    fp_add_u32(s, 0xffffffffu - mode);
#ifdef HAVE_DIRCACHE
    struct dircache_tree tree;
    char name[MAX_PATH];
    size_t lens[DIRCACHE_TREE_DEPTH];
    int rc = dircache_tree_start(&tree, top);
    if (rc <= 0)
    {
        if (rc < 0)
            s->doubt = "a folder not cached whole";
        return rc == 0;
    }
    lens[0] = len;
    struct dircache_tree_info dinfo;
    unsigned int n = 0;
    while ((rc = dircache_tree_next(&tree, name, sizeof(name), &dinfo)) > 0)
    {
        const int depth = tree.depth;
        const size_t dlen = lens[depth], nlen = strlen(name);
        if (dlen + 1 + nlen >= sizeof(path))
        {
            s->doubt = "a path too long";
            return false;
        }
        path[dlen] = PATH_SEPCH;
        memcpy(path + dlen + 1, name, nlen + 1);
        const struct fp_info info = { dinfo.attr, dinfo.size, dinfo.time };
        if (fp_entry(s, mode, depth, path, name, &info))
        {
            if (dircache_tree_enter(&tree) < 0)
            {
                s->doubt = "a folder not cached whole";
                return false;
            }
            lens[tree.depth] = dlen + 1 + nlen;
        }
        if (s->doubt)
            return false;
        if (!(++n & 255))
            yield();
    }
    if (rc < 0)
        s->doubt = "the dircache changed under the walk";
    return rc == 0;
#else
    return fp_walk_dir(s, mode, path, len, 0);
#endif
}

/* The walks of the files the check reads: the outside one from the scan's
   roots as do_tagcache_build() makes them of "/", every volume shown */
static bool fp_files(struct fp_sum *outside, struct fp_sum *finder)
{
#if defined(HAVE_MULTIVOLUME)
#ifdef SIMULATOR
    /* the simulator's "/" as it is, but in its volume-root mode, where the
       scan's roots are the iPod's (filesystem-sim.c) */
    if (!sim_root_is_volume())
    {
        fp_walk(outside, FP_OUTSIDE, PATH_ROOTSTR);
        if (!outside->doubt)
            fp_walk(finder, FP_FINDER, ITUNESDB_MUSIC_DIR);
        return !outside->doubt && !finder->doubt;
    }
#endif
    extern bool ns_volume_is_visible(int volume); /*rb_namespace.c*/
    char root[VOL_MAX_LEN + 1];
    bool any = false;
    for (int v = 0; v < NUM_VOLUMES && !outside->doubt; v++)
    {
        if (!ns_volume_is_visible(v))
            continue;
        make_volume_root(v, root);
        any = true;
        fp_walk(outside, FP_OUTSIDE, root);
    }
    if (!any)
        fp_walk(outside, FP_OUTSIDE, PATH_ROOTSTR);
    /* on the first volume, by its name, as the entries' paths have it */
    char top[VOL_MAX_LEN + sizeof(ITUNESDB_MUSIC_DIR) + 1];
    strcpy(top + make_volume_root(0, top), ITUNESDB_MUSIC_DIR);
#else
    fp_walk(outside, FP_OUTSIDE, PATH_ROOTSTR);
    const char *top = ITUNESDB_MUSIC_DIR;
#endif
    if (!outside->doubt)
        fp_walk(finder, FP_FINDER, top);
    return !outside->doubt && !finder->doubt;
}

/* the database as it is, and what the check goes by besides the files;
   the core one in *core, if given, as it is before the files every sync
   changes: Finder's iTunesDB, and the Sort fields its import writes */
static bool fp_identity(struct fp_sum *s, uint64_t *core)
{
    fp_add_name(s, rbversion);
    fp_add_u32(s, FP_VERSION);
    fp_add_u32(s, language_first());
    /* Use Sort Fields Off, which On, as before the setting, leaves out */
    if (!sort_fields_wanted())
        fp_add_u32(s, ORDER_NAMES_ONLY);
    fp_add_u32(s, current_tcmh.commitid);
    fp_add_u32(s, current_tcmh.tch.entry_count);
    fp_add_u32(s, current_tcmh.tch.datasize);
    fp_walk(s, FP_DATABASE, tc_stat.db_path);
    if (core)
        *core = s->h;
    if (!s->doubt)
        fp_walk(s, FP_IMPORTED, tc_stat.db_path);
    if (!s->doubt)
        fp_walk(s, FP_ITUNES, "/iPod_Control/iTunes");
    return !s->doubt;
}

/* why the check can't be skipped, whatever the files: NULL if it can. For
   an import's decision (importing), before its database is loaded and its
   counts are in, which its pass is due for until then: those are asked
   for at its save (fp_import_end(), fp_work_left()). */
static const char *fp_doubt(bool importing)
{
    if (strcmp(global_settings.tagcache_scan_paths, PATH_ROOTSTR))
        return "the scan's folders set by hand";
    if (strcasecmp(tc_stat.db_path, ROCKBOX_DIR))
        return "the database's folder set by hand";
    if (restore_pending)
        return "a restore of the statistics pending";
    if (no_space || tc_stat.commit_delayed || commit_no_memory
        || update_left_out)
        return "a commit put off";
    if (importing)
    {
        if (!tc_stat.ready)
            return "the database not ready";
    }
    else if (!tc_stat.ready || !tc_stat.ramcache || tagcache_ram_pending())
        return "the database not in memory";
    /* the files' names as the check finds them, their paths from the
       dircache, their references taken again after it (Q_FILE_REFS) */
    else if (!ram_paths_all() && (ram_names_handle <= 0 || ram_names_overflow))
        return "the songs' names not all in memory";
    else if (itunesdb_pass_due())
        return "Finder's import due again";
#ifdef HAVE_DIRCACHE
    struct dircache_info info;
    dircache_get_info(&info);
    if (info.status != DIRCACHE_READY)
        return "the dircache not ready";
    if (info.full_count)
        return "files the dircache had no room for";
#endif
    return NULL;
}

/* a clock in microseconds, for the notes' times: their differences are
   right across its wrap */
static unsigned long fp_us(void)
{
#ifdef USEC_TIMER
    return USEC_TIMER;
#else
    return (unsigned long)current_tick * (1000000 / HZ);
#endif
}

static long fp_ms_since(unsigned long start)
{
    return (long)((fp_us() - start) / 1000);
}

/* The files' sums now, for the check about to run or an import's decision
   (importing, fp_doubt()), kept for the save: NULL, or the doubt */
static const char *fp_files_take(struct fp_record *now, bool importing)
{
    struct fp_sum outside, finder;
    fp_sum_init(&outside);
    fp_sum_init(&finder);
    const char *doubt = fp_doubt(importing);
    if (!doubt && !fp_files(&outside, &finder))
        doubt = outside.doubt ? outside.doubt : finder.doubt;
    fp_pending_valid = false;
    fp_pending_after_import = false;
    if (doubt)
        return doubt;
    memset(now, 0, sizeof(*now));
    now->outside = outside.h;
    now->finder = finder.h;
    now->files = outside.files + finder.files;
    fp_pending = *now;
    fp_pending_songs = outside.ignores ? -1 : outside.songs;
    fp_pending_valid = true;
    return NULL;
}

/* the same for a check: true, or false with a note of the doubt */
static bool fp_files_now(const char *what, struct fp_record *now)
{
    const unsigned long start = fp_us();
    const char *doubt = fp_files_take(now, false);
    if (doubt)
        health_note("%s: no fingerprint (%s), %ld ms", what, doubt,
                    fp_ms_since(start));
    return !doubt;
}

static int fp_outside_songs(void)
{
    return fp_pending_valid ? fp_pending_songs : -1;
}

#ifdef TAGCACHE_READ_WATCH
/* At a scan's start, and for an import that needs none: the unreadable
   songs the last check that went through listed after its record in
   FP_FILE, by their keys (unreadable_known[]), whichever firmware saved
   them. True with all of them read, or none listed; false, none known,
   where the list isn't read whole. The names' room begins again, as at a
   check's start. */
static bool unreadable_known_load(void)
{
    unreadable_known_count = unreadable_skipped = 0;
    unreadable_named = unreadable_names_bytes = 0;
    if (!fp_saved_valid || !fp_saved.unreadable)
        return true;
    if (fp_saved.unreadable > UNREADABLE_MAX)
        return false;
    const ssize_t size = fp_saved.unreadable * sizeof(unreadable_known[0]);
    const int fd = open(FP_FILE, O_RDONLY);
    if (fd < 0)
        return false;
    struct fp_record r;
    /* the record loaded at boot, which the list goes with */
    const bool whole = read(fd, &r, sizeof(r)) == sizeof(r)
                       && r.crc == fp_saved.crc
                       && read(fd, unreadable_known, size) == size;
    close(fd);
    if (!whole || crc_32(unreadable_known, size, 0xffffffff)
                  != fp_saved.unreadable_crc)
        return false;
    unreadable_known_count = fp_saved.unreadable;
    return true;
}

/* A song new to the scan, of the size and time the scan has for it: true
   when the saved list has its key (unreadable_key()), unreadable by the
   same name, size and time; it isn't parsed again, and a check keeps it
   for its fingerprint as the parse would have (unreadable_add()). False to
   parse it. The keys are in memory, at most UNREADABLE_MAX compared. */
static bool unreadable_as_before(const char *path, uint64_t hash, off_t size,
                                 unsigned long mtime)
{
    if (!unreadable_known_count)
        return false;
    const uint64_t key = unreadable_key(hash, size, mtime);
    unsigned int k = 0;
    while (k < unreadable_known_count && unreadable_known[k] != key)
        k++;
    if (k == unreadable_known_count)
        return false;
    unreadable_skipped++;
    const char *what = NULL, *cut, *name;
    if (scan_outside)
    {
        unreadable_keep(key, 0, &what);
        check_unreadable++;
        damaged_note(DAMAGED_UNREADABLE, size, path);
    }
    if ((name = unreadable_name(path, &cut)))
    {
        if (what)
        {
            unreadable_named++;
            health_note("library check: unreadable as before, not parsed:"
                        " %ld bytes, %s: %s%s", (long)size, what, cut, name);
        }
        else
            health_note("library scan: unreadable as before, not parsed:"
                        " %ld bytes: %s%s", (long)size, cut, name);
    }
    return true;
}
#endif

/* At tagcache_check_sync(), with the dircache built: true if nothing the
   check reads changed since the last check that went through */
static bool fp_check_skip(void)
{
    const unsigned long start = fp_us();
    struct fp_record now;
    if (!fp_files_now("library check", &now))
        return false;
    struct fp_sum identity;
    fp_sum_init(&identity);
    if (!fp_identity(&identity, NULL))
    {
        fp_pending_valid = false;
        health_note("library check: no fingerprint (%s), %ld ms",
                    identity.doubt, fp_ms_since(start));
        return false;
    }
    const long ms = fp_ms_since(start);
    if (!fp_saved_valid)
    {
        health_note("library check: no fingerprint (%s), %lu files, %ld ms",
                    fp_saved_other ? "one of another format" : "none saved",
                    (unsigned long)now.files, ms);
        return false;
    }
    const bool outside = now.outside != fp_saved.outside;
    const bool finder = now.finder != fp_saved.finder;
    const bool database = identity.h != fp_saved.identity;
    if (!outside && !finder && !database)
    {
        fp_pending_valid = false;
        /* the unreadable songs among them, by their names, sizes and times
           alone (TAGCACHE_READ_WATCH): none read */
        if (fp_saved.unreadable)
            health_note("library check skipped: unchanged, %lu files, %ld ms;"
                        " unreadable songs remembered %lu",
                        (unsigned long)now.files, ms,
                        (unsigned long)fp_saved.unreadable);
        else
            health_note("library check skipped: unchanged, %lu files, %ld ms",
                        (unsigned long)now.files, ms);
        return true;
    }
    health_note("library check: changed (%s%s%s%s%s), %lu files, %ld ms",
                outside ? "songs outside Finder's folder" : "",
                outside && (finder || database) ? ", " : "",
                finder ? "Finder's folder" : "",
                finder && database ? ", " : "",
                database ? "the database" : "",
                (unsigned long)now.files, ms);
    return false;
}

static uint32_t fp_crc(const struct fp_record *r)
{
    return crc_32(r, offsetof(struct fp_record, crc), 0xffffffff);
}

/* at boot: the one saved, if it's whole and of this format */
static void fp_load(void)
{
    struct fp_record r;
    const int fd = open(FP_FILE, O_RDONLY);
    if (fd < 0)
        return;
    const bool whole = read(fd, &r, sizeof(r)) == sizeof(r);
    close(fd);
    fp_saved_valid = whole && r.magic == FP_MAGIC && r.version == FP_VERSION
                     && r.crc == fp_crc(&r);
    fp_saved_other = whole && r.magic == FP_MAGIC && r.version != FP_VERSION;
    if (fp_saved_valid)
        fp_saved = r;
}

/* At the end of the check the files' sums were taken for: saved with the
   database's identity now, if it went through with the database as the
   files are (incomplete NULL); else a note why not. The one saved before
   stays: it is of a database as its files were, which the identity tells
   apart from any other. */
static void fp_check_end(const char *incomplete)
{
    if (!fp_pending_valid)
        return;
    fp_pending_valid = false;
    struct fp_record r = fp_pending;
    struct fp_sum identity;
    fp_sum_init(&identity);
    uint64_t core = 0;
    if (!incomplete && !fp_identity(&identity, &core))
        incomplete = identity.doubt;
    if (incomplete)
    {
        health_note("library check: fingerprint not saved (%s)", incomplete);
        return;
    }
    r.magic = FP_MAGIC;
    r.version = FP_VERSION;
    r.identity = identity.h;
    r.core = core;
    r.flags = 0;
    if (fp_pending_after_import && itunesdb_songs_sum(&r.songs))
        r.flags |= FP_AFTER_IMPORT;
    else
        r.songs = 0;
    r.images = outside_images;
    /* the unreadable songs' keys after it, the first UNREADABLE_MAX met */
    const void *list = NULL;
    size_t list_size = 0;
    r.unreadable = r.unreadable_crc = 0;
#ifdef TAGCACHE_READ_WATCH
    list = unreadable;
    list_size = unreadable_kept * sizeof(unreadable[0]);
    r.unreadable = unreadable_kept;
    r.unreadable_crc = crc_32(unreadable, list_size, 0xffffffff);
#endif
    r.crc = fp_crc(&r);
    const int fd = whole_file_open(FP_FILE);
    if (fd < 0
        || !whole_file_close(fd, FP_FILE,
                             write(fd, &r, sizeof(r)) == sizeof(r)
                             && (!list_size
                                 || write(fd, list, list_size)
                                    == (ssize_t)list_size)))
    {
        health_note("library check: fingerprint not written");
        return;
    }
    fp_saved = r;
    fp_saved_valid = true;
    fp_saved_other = false;
    health_note("library check: fingerprint saved, %lu files",
                (unsigned long)r.files);
}

/* why the database in memory can't be told by its identity now, as for the
   car's table: NULL if it can */
static const char *table_doubt(void)
{
    if (!tc_stat.ready || !tc_stat.ramcache || !tcramcache.hdr
        || tagcache_ram_pending())
        return "the database not in memory";
    if (tc_stat.commit_step > 0 || import_phase != TAGCACHE_IMPORT_NONE)
        return "the database being changed";
    if (no_space || tc_stat.commit_delayed || commit_no_memory
        || update_left_out)
        return "a commit put off";
    if (!ram_paths_all())
        return "the songs' paths not all in memory";
#ifdef HAVE_DIRCACHE
    struct dircache_info info;
    dircache_get_info(&info);
    if (info.status != DIRCACHE_READY)
        return "the dircache not ready";
    if (info.full_count)
        return "files the dircache had no room for";
#endif
    return NULL;
}

/* Each entry, a byte: deleted (the iPod's own Delete makes no commit), or
   else its kind (ram_kinds_refresh() changes it without one) and whether
   its path is in memory; a deleted one's are never read, and a load leaves
   them out. The paths themselves are those of the database's files as they
   were loaded (ram_path_add()), which the identity tells. Without a yield,
   as a load after a commit would free what it reads: a few ms. */
static void fp_entries(struct fp_sum *s)
{
    const long n = current_tcmh.tch.entry_count;
    const uint32_t *offsets = core_get_data_pinned(ram_paths_handle);
    unsigned char run[256];
    size_t k = 0;
    fp_add_u32(s, n);
    for (long i = 0; i < n; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        run[k++] = (idx->flag & FLAG_DELETED)
                   ? 0x01 : ram_kind(i) << 1 | (offsets[i] ? 0x10 : 0);
        if (k == sizeof(run))
        {
            fp_add(s, run, k);
            k = 0;
        }
    }
    fp_add(s, run, k);
    core_put_data_pinned((void *)offsets);
}

bool tagcache_table_identity(uint64_t *sum, const char **doubt)
{
    const char *why = table_doubt();
    struct fp_sum s;
    fp_sum_init(&s);
    if (!why && !fp_identity(&s, NULL))
        why = s.doubt;
    /* again after the walk's yields, a commit's load maybe begun meanwhile;
       then none until the pass is over. ram_paths_all() says the offsets
       are there for every entry. */
    if (!why)
        why = table_doubt();
    if (!why)
        fp_entries(&s);
    *sum = s.h;
    *doubt = why;
    return !why;
}

bool tagcache_folder_sum(uint64_t *sum, const char *top,
                         int (*take)(const char *name, bool folder, int depth),
                         const char **doubt)
{
    struct fp_sum s;
    fp_sum_init(&s);
    s.h = *sum;
    s.take = take;
    fp_add_name(&s, top);
    fp_walk(&s, FP_TAKE, top);
    *sum = s.h;
    *doubt = s.doubt;
    return !s.doubt;
}
#endif /* TAGCACHE_FINGERPRINT */

/* the new files of a scan before, as of one whose commit found no buffer */
static void commit_waiting(void)
{
    if (db_file_exists(TAGCACHE_FILE_TEMP))
    {
        allocate_tempbuf();
        commit();
        free_tempbuf();
    }
}

static bool update_and_reload(void)
{
    /* one waits from before: it goes in first, or the scan would be skipped
       for it and miss the new files */
    const bool no_database = !db_file_exists(TAGCACHE_FILE_MASTER);
    commit_waiting();
    /* one that began the database: this import goes on with its first
       build. Cut short again, the next boot finds a database, and the songs
       after the cut are new to it, as after any import. */
    commit_first_build = no_database && db_file_exists(TAGCACHE_FILE_MASTER);
    /* one whose commit was put off, as for want of memory: the scan is
       skipped for it, and the songs after its cut wait for the next import */
    const bool waited = db_file_exists(TAGCACHE_FILE_TEMP);
    tagcache_build();
    itunesdb_forget_metadata(); /* if the scan was skipped */
    bool scanned = !scan_cut_short;
    if (scanned && db_file_exists(TAGCACHE_FILE_TEMP))
    {
        /* The commit kept its file for want of memory, with no buffer or
           too small a one: tried once more with one taken first, as at
           boot. Under the commit's phase (SAVING), as the build leaves it,
           whose bar counts its steps: not under the load's, whose bar
           waited at its start through it */
        if (import_phase == TAGCACHE_IMPORT_SCANNING)
            set_import_phase(TAGCACHE_IMPORT_SAVING);
        allocate_tempbuf();
        commit();
        free_tempbuf();
    }
    if (import_phase != TAGCACHE_IMPORT_NONE
        && import_phase != TAGCACHE_IMPORT_CHECKING)
        set_import_phase(TAGCACHE_IMPORT_LOADING);
    /* The import isn't done: its scan was skipped for that file, and
       iTunesDB's songs were let go. Tried again by the next import, the next
       boot's, or USB's when iTunesDB differs from its stamp, which commits
       the file first if it still waits, then scans; only then is it
       stamped. */
    if (waited)
    {
        health_note("import not completed: scan skipped for a waiting scan"
                    " file, %s", db_file_exists(TAGCACHE_FILE_TEMP) ?
                    "its commit put off again" : "committed at the second try");
        scanned = false;
    }
    /* a sync can change the Sort fields alone, which no commit has taken */
#ifdef TAGCACHE_COMPACT
    /* and the deleted entries left out before the counts are read, which
       the sort's commit does too */
    if (scanned && !resort_if_stale())
        compact_if_due(NULL);
#else
    if (scanned)
        resort_if_stale();
#endif
#ifdef HAVE_TC_RAMCACHE
    reload_after_commit();
    /* without enough memory for it, the database still works from disk */
    if (!tc_stat.ready)
        tagcache_commit_finalize();
#endif
    commit_first_build = false;
    /* a commit left for room has the import tried again, as a scan cut short;
       so does one without a database, its files dropped for want of memory */
    return scanned && !no_space && db_file_exists(TAGCACHE_FILE_MASTER);
}

#ifdef TAGCACHE_FINGERPRINT
/* What is left to do that a fingerprint saved now would have skipped, for
   a check's or an import's save: NULL for nothing */
static const char *fp_work_left(void)
{
    if (db_file_exists(TAGCACHE_FILE_TEMP) || tc_stat.commit_delayed
        || commit_no_memory || update_left_out || no_space)
        return "a commit put off";
    if (restore_pending)
        return "a restore of the statistics pending";
    if (!tc_stat.ready || !tc_stat.ramcache
        || (!ram_paths_all() && (ram_names_handle <= 0 || ram_names_overflow)))
        return "the database not in memory";
    if (order_stale())
        return "the order to sort again";
    return NULL;
}

/* Why the check just done may not stand for the files as they are, NULL if
   it can: it went through, nothing stopped it, and nothing is left for the
   next one */
static const char *check_incomplete(bool passes)
{
    if (!passes)
        return "the database not in memory, or a pass failed";
    if (check_event_queue() || usb_stopped_pass)
        return "stopped by USB or a switch off";
    if (!outside_images_valid || scan_cut_short || scan_failed)
        return "its walk cut short";
    if (check_failures)
        return "a file or folder failed";
    if (walk_too_deep || walk_loops)
        return "folders passed over";
    if (!synced_pass_done)
        return "Finder's folder not looked at";
    if (outside_unwalked)
        return "songs in folders the walk doesn't go through";
    return fp_work_left();
}
#endif

/* The songs outside Finder's folder: those gone first, so that a file moved
   or renamed has its counts and rating back when the scan adds it again,
   then the new ones; and Finder's songs gone, iTunesDB as synced */
static void check_outside(void)
{
    cpu_boost(true);
    check_running = true;
    check_skips_synced = scan_outside = true;
    outside_images = 0;
    outside_images_valid = false;
#ifdef TAGCACHE_FINGERPRINT
    outside_unwalked = 0;
    synced_pass_done = false;
    usb_stopped_pass = false;
#endif
    check_failures = 0;
#ifdef TAGCACHE_READ_WATCH
    check_unreadable = unreadable_kept = 0;
    unreadable_named = unreadable_names_bytes = 0;
    unreadable_bytes = 0;
    damaged_begin();
#endif
    /* new files one waits with, from before: their entries are looked for
       too, in memory */
    commit_waiting();
    /* and after a load USB stopped */
    reload_after_commit();
    bool passes = false;
#ifdef HAVE_TC_RAMCACHE
    /* not from the disk, for seconds, as without the memory */
    if (tc_stat.ramcache)
#endif
    {
        const bool refs = check_deleted_file_refs(true);
        /* With songs new it commits, then loads (Saving Library, Loading
           Library); then the check's phase again for Finder's walk and pass
           (Scanning Synced Songs), as its bar planned them
           (check_bar_plan()), from where its walk left that bar. After an
           import all of it is the check's one bar (tagcache_get_step()) */
        const bool updated = update_and_reload();
        if (import_phase == TAGCACHE_IMPORT_LOADING)
            set_import_phase(TAGCACHE_IMPORT_CHECKING);
        check_synced_files();
        passes = refs && updated;
    }
    check_skips_synced = scan_outside = false;
#ifdef TAGCACHE_READ_WATCH
    if (check_unreadable)
        health_note("library check: unreadable songs left out %u,"
                    " remembered %u with %lu bytes, not named %u, not parsed"
                    " again %u", check_unreadable, unreadable_kept,
                    /* no %llu in the iPod's printf (vuprintf.c) */
                    (unsigned long)MIN(unreadable_bytes, ULONG_MAX),
                    check_unreadable - unreadable_named, unreadable_skipped);
    /* Whole where the walk ran to its end: not cut short, as by USB, a
       switch off, a top folder not opened or a failed write
       (check_incomplete()'s "its walk cut short"), nor stopped by USB
       anywhere in the check. A folder that fails below the top, or passed
       over, is the library's as it is: the list stands for the walk as the
       check could make it. Before the fingerprint, whatever came of it. */
    damaged_end(outside_images_valid && !scan_cut_short && !scan_failed
                && !usb_stopped_pass);
#endif
#ifdef TAGCACHE_FINGERPRINT
    fp_check_end(check_incomplete(passes));
#else
    (void)passes;
#endif
    check_running = false;
    cpu_boost(false);
}

#ifdef TAGCACHE_FINGERPRINT
/* After an import that went through, on its screen: the check run on as
   tagcache_check_sync() would run it, its phase set and its files summed
   first; false where it wouldn't, or its fingerprint can't be saved, the
   check then left to the next boot or USB. Whole: the import's scan and
   passes left none of Finder's songs out, as for a read that failed, a
   folder passed over or want of memory; its fingerprint then says so
   (FP_AFTER_IMPORT). */
static bool fp_chain_due(bool whole)
{
    if (check_event_queue() || itunesdb_changed() || restore_pending
        || !global_settings.tagcache_ram || global_settings.tagcache_autoupdate
        || (audio_status() & AUDIO_STATUS_PLAY))
        return false;
    import_done = import_total = 0;
    set_import_phase(TAGCACHE_IMPORT_CHECKING);
#ifdef HAVE_DIRCACHE
    dircache_wait();
#endif
    struct fp_record now;
    if (!fp_files_now("library check after the import", &now))
        return false;
    fp_pending_after_import = whole;
    health_note("library check after the import, %lu files",
                (unsigned long)now.files);
    return true;
}

/* After a sync's reading, before its scan: true when neither the scan nor
   the passes over the songs gone, nor the check after the import, would
   find anything. iTunesDB lists the songs the last import had, with their
   tags (itunesdb_songs_changed()); the last check that went through came
   after an import of those same songs, whose scan left none out that it
   could add (FP_AFTER_IMPORT); and since then no file the check reads
   changed, nor the database but for its statistics (the core identity).
   The database then has every song this iTunesDB lists that the scan could
   add, whose file is there, as the scan would make it, and is as the files
   are outside Finder's folder. What the scan leaves to its end is asked for
   too: a scan's file waiting, the songs read once for their marks. The
   files' sums and the unreadable songs' keys are kept for the fingerprint
   saved after the counts (fp_import_end()), with the images' sum that check
   found. A file changed in place with its name, size and time is the
   check's own boundary. One line in health.log either way. */
static bool import_unchanged(void)
{
    const unsigned long start = fp_us();
    char names[32];
    snprintf(names, sizeof(names), TAGCACHE_FILE_INDEX, tag_filename);
    uint64_t songs;
    const char *why = itunesdb_songs_changed();
    if (!why && !fp_saved_valid)
        why = fp_saved_other ? "a fingerprint of another format"
                             : "no fingerprint saved";
    if (!why && (!(fp_saved.flags & FP_AFTER_IMPORT)
                 || !itunesdb_songs_sum(&songs) || songs != fp_saved.songs))
        why = "the last check not after an import of these songs";
    if (!why && (!global_settings.tagcache_ram
                 || global_settings.tagcache_autoupdate
                 || (audio_status() & AUDIO_STATUS_PLAY)))
        why = "the database's settings, or music playing";
    if (!why && db_file_exists(TAGCACHE_FILE_TEMP))
        why = "a scan's file waits for its commit";
    if (!why && db_file_exists(names)
        && (!db_file_exists(TAGCACHE_FILE_COMPILATIONS)
            || !db_file_exists(TAGCACHE_FILE_ADVISORIES)
            || !db_file_exists(TAGCACHE_FILE_ALBUMARTISTS)))
        why = "songs to read once for their marks";
    if (why)
    {
        health_note("import: songs looked at (%s)", why);
        return false;
    }
    /* the walk's wait, and the load after, are the library's update: the
       walk shown as Looking for New Songs, which the scan goes on with if a
       song changed (tagcache_get_step()) */
    unchanged_walk = true;
    set_import_phase(TAGCACHE_IMPORT_LOADING);
#ifdef HAVE_DIRCACHE
    dircache_wait();
#endif
    struct fp_record now;
    struct fp_sum identity;
    fp_sum_init(&identity);
    uint64_t core = 0;
    why = fp_files_take(&now, true);
    if (!why && !fp_identity(&identity, &core))
        why = identity.doubt;
    if (!why && now.outside != fp_saved.outside)
        why = "songs outside Finder's folder changed";
    if (!why && now.finder != fp_saved.finder)
        why = "Finder's folder changed";
    if (!why && core != fp_saved.core)
        why = "the database changed";
#ifdef TAGCACHE_READ_WATCH
    /* the list as the check's own, for a save without one */
    check_unreadable = unreadable_kept = 0;
    unreadable_bytes = 0;
    if (!why && !unreadable_known_load())
        why = "the unreadable songs' list not read";
    if (!why)
    {
        memcpy(unreadable, unreadable_known,
               unreadable_known_count * sizeof(unreadable[0]));
        check_unreadable = unreadable_kept = unreadable_known_count;
    }
#endif
    const long ms = fp_ms_since(start);
    if (why)
    {
        fp_pending_valid = false;
        health_note("import: songs looked at (%s), %ld ms", why, ms);
        return false;
    }
    unchanged_walk = false; /* the load follows */
    outside_images = fp_saved.images;
    outside_images_valid = true;
    health_note("import: no song changed, %lu files, %ld ms; scan and"
                " checks left out", (unsigned long)now.files, ms);
    return true;
}

/* For an import import_unchanged() let through, once its counts are in:
   the fingerprint saved, as the check after it would save it */
static void fp_import_end(void)
{
    const char *why = check_event_queue() || usb_stopped_pass
        ? "stopped by USB or a switch off"
        : itunesdb_changed() || itunesdb_pass_due() ? "the import not done"
        : fp_work_left();
    fp_pending_after_import = true;
    fp_check_end(why);
}

/* update_and_reload() for an import whose scan would find nothing: the Sort
   fields a sync may change alone, and the database in memory */
static bool reload_unchanged(void)
{
    itunesdb_forget_metadata();
    set_import_phase(TAGCACHE_IMPORT_LOADING);
    resort_if_stale();
#ifdef HAVE_TC_RAMCACHE
    reload_after_commit();
    if (!tc_stat.ready)
        tagcache_commit_finalize();
#endif
    return !no_space && db_file_exists(TAGCACHE_FILE_MASTER);
}
#endif

/* How many different values a tag has, as artists or albums */
int tagcache_get_tag_count(int tag)
{
    struct tagcache_header header;
    const int fd = open_tag_fd(&header, tag, false);
    if (fd < 0)
        return -1;
    close(fd);
    return header.entry_count;
}

int tagcache_get_song_count(void)
{
    return song_count;
}

bool tagcache_take_no_space(void)
{
    const bool was = no_space;
    no_space = false;
    return was;
}

int tagcache_get_import(int *done, int *total)
{
    int phase = import_phase;
    *done = import_done;
    *total = import_total;
    /* the commit's and the load's own bars */
    if (phase == TAGCACHE_IMPORT_SAVING)
    {
        *done = MIN(commit_built, commit_steps());
        *total = commit_steps();
    }
    else if (phase == TAGCACHE_IMPORT_LOADING)
    {
        *done = load_done;
        *total = BAR_WHOLE;
    }
    return phase;
}

/* done of total of a part from `from` to `to` of a bar at done: short of
   the part's end while it goes on, which the step after it ends */
static void step_part(int *done, int *total, long at, long from, long to)
{
    *total = to > from ? (int)(to - from) : 0;
    *done = *total > 0 ? (int)MIN(MAX(at - from, 0), *total - 1) : 0;
}

int tagcache_get_step(int *done, int *total, bool whole_check)
{
    const int phase = import_phase;
    const int part = import_part;
    const long at = import_done, all = import_total;
    *done = *total = 0;
    switch (phase)
    {
        case TAGCACHE_IMPORT_NONE:
            return TAGCACHE_STEP_NONE;
        case TAGCACHE_IMPORT_PLAYS: /* no count */
            return TAGCACHE_STEP_PLAYS;
        case TAGCACHE_IMPORT_READING:
#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
            if (plays_due && global_settings.listening_history)
                return TAGCACHE_STEP_PLAYS;
#endif
            *done = at;
            *total = all;
            return TAGCACHE_STEP_READING;
        case TAGCACHE_IMPORT_SCANNING:
            *done = at;
            *total = all;
            return TAGCACHE_STEP_SCANNING;
        case TAGCACHE_IMPORT_COVERS:
        case TAGCACHE_IMPORT_SLIDES:
            *done = at;
            *total = all;
            return TAGCACHE_STEP_SLIDES;
        default:
            break;
    }
#ifndef __PCTOOL__
    /* With whole_check, as after an import or after the boot's own work,
       the check is one bar, as planned by check_bar_plan(), its commit and
       load and Finder's walk and pass in it: the words of those steps are
       the import's or the boot's own, before it, if they ran. Through its
       commit and load the bar waits where its walk left it */
    if (check_running && whole_check
        && (phase == TAGCACHE_IMPORT_CHECKING || phase == TAGCACHE_IMPORT_SAVING
            || phase == TAGCACHE_IMPORT_LOADING))
    {
        *done = all > 0 ? (int)MIN(MAX(at, 0), all - 1) : 0;
        *total = MAX(all, 0);
        return TAGCACHE_STEP_SIDELOADED;
    }
    if (phase == TAGCACHE_IMPORT_CHECKING)
    {
        /* its fingerprint's walk and the commit of a scan waiting, before
           the plan, at none */
        if (all <= 0)
            return part == IMPORT_PART_SYNCED ? TAGCACHE_STEP_SYNCED
                                              : TAGCACHE_STEP_SIDELOADED;
        if (part == IMPORT_PART_SYNCED)
        {
            step_part(done, total, at, check_synced_at, all);
            return TAGCACHE_STEP_SYNCED;
        }
        if (whole_check)
        {
            *done = (int)MIN(MAX(at, 0), all - 1);
            *total = all;
        }
        else
            step_part(done, total, at, 0, check_synced_at);
        return TAGCACHE_STEP_SIDELOADED;
    }
    if (phase == TAGCACHE_IMPORT_COUNTS)
    {
        if (part == IMPORT_PART_HISTORY) /* no count */
            return TAGCACHE_STEP_HISTORY;
        if (counts_entries <= 0) /* not planned yet */
            return part == IMPORT_PART_SYNCED ? TAGCACHE_STEP_SYNCED
                                              : TAGCACHE_STEP_COUNTS;
        if (part == IMPORT_PART_SYNCED)
        {
            step_part(done, total, at, counts_passed(),
                      counts_passed() + counts_walk + counts_entries);
            return TAGCACHE_STEP_SYNCED;
        }
        /* the passes to COUNTS_PASSES of the bar, the import's writes after
           them, the state's and the tags', short of its end */
        const long passed = counts_passed();
        *done = (int)(COUNTS_PASSES * MIN(MAX(at, 0), passed) / passed);
        *total = BAR_WHOLE;
        return TAGCACHE_STEP_COUNTS;
    }
#endif
    if (phase == TAGCACHE_IMPORT_SAVING)
    {
        *done = MIN(commit_built, commit_steps());
        *total = commit_steps();
        return TAGCACHE_STEP_SAVING;
    }
    if (phase == TAGCACHE_IMPORT_LOADING)
    {
        if (unchanged_walk) /* no count */
            return TAGCACHE_STEP_SCANNING;
        *done = MIN(load_done, BAR_WHOLE - 1);
        *total = BAR_WHOLE;
        return TAGCACHE_STEP_LOADING;
    }
#if defined(HAVE_TC_RAMCACHE) && !defined(__PCTOOL__)
    if (phase == TAGCACHE_IMPORT_PLAYLISTS && playlists_loading)
    {
        *done = MIN(load_done, BAR_WHOLE - 1);
        *total = BAR_WHOLE;
        return TAGCACHE_STEP_LOADING;
    }
#endif
    if (phase == TAGCACHE_IMPORT_PLAYLISTS)
    {
        *done = at;
        *total = all;
        return TAGCACHE_STEP_PLAYLISTS;
    }
    /* Listening History's report, on its own screen */
    *done = at;
    *total = all;
    return TAGCACHE_STEP_OTHER;
}

int tagcache_import_kind(void)
{
    return import_kind;
}

/* The artwork was renamed by a menu and the covers' index isn't made for it
   yet: owed from tagcache_covers_changed() until the pass has run, which
   USB, come between, must not hand the disk over without. Claimed from
   before the rename. */
static volatile bool covers_pass_owed, covers_claimed;

/* The database's memory an import takes when it finds none
   (ram_room_give()): its names and paths, then the rest of it */
enum ram_room { RAM_ROOM_NONE, RAM_ROOM_NAMES, RAM_ROOM_CACHE };
#ifdef HAVE_TC_RAMCACHE
/* of one step of the boot, a sync or a pass, until ram_room_note() */
static struct
{
    enum ram_room asked; /* the last part asked for */
    enum ram_room freed; /* the last part freed: none if nothing was there */
} ram_room_state;

/* An import (itunesdb_import_tracks(), itunesdb_import(),
   itunesdb_import_playlists()) found no memory: the database's given as a
   commit takes it, once no search holds it (commit()), its names first,
   then the rest. False with nothing left to give. On this thread, never
   within a search of its own, which the wait would never see end. */
static bool ram_room_give(void)
{
    if (ram_room_state.asked == RAM_ROOM_NONE)
    {
        ram_room_state.asked = RAM_ROOM_NAMES;
        while (write_lock)
            sleep(1);
        tc_stat.ramcache = false;
        if (ram_names_handle > 0 || ram_paths_handle > 0)
        {
            free_ram_names();
            ram_room_state.freed = RAM_ROOM_NAMES;
            return true;
        }
    }
    if (ram_room_state.asked == RAM_ROOM_NAMES)
    {
        ram_room_state.asked = RAM_ROOM_CACHE;
        if (tcramcache.handle > 0)
        {
            free_ramcache(); /* the names were given above */
            ram_room_state.freed = RAM_ROOM_CACHE;
            return true;
        }
    }
    return false;
}

/* What the step was given, noted, and forgotten for the next: true if
   anything was freed */
static bool ram_room_note(const char *step)
{
    const enum ram_room freed = ram_room_state.freed;
    if (freed != RAM_ROOM_NONE)
        health_note("%s: short of memory, the database's %s given, loaded"
                    " again after it", step,
                    freed == RAM_ROOM_CACHE ? "memory" : "names and paths");
    ram_room_state.asked = ram_room_state.freed = RAM_ROOM_NONE;
    return freed != RAM_ROOM_NONE;
}

/* After an import given the database's memory: loaded again with load;
   else its room taken back if gone, by whatever let it go (a commit frees
   it too), for the boot's load or the idle thread's
   (tagcache_ram_pending()), which need it */
static void ram_room_back(const char *step, bool load)
{
    if (!ram_room_note(step))
        return;
    if (load)
    {
        const int phase = import_phase;
        set_import_phase(TAGCACHE_IMPORT_LOADING);
        reload_after_commit();
        set_import_phase(phase);
    }
    else if (tcramcache.handle <= 0)
        reallocate_ramcache();
}
#else
static bool ram_room_give(void)
{
    return false;
}

static bool ram_room_note(const char *step)
{
    (void)step;
    return false;
}

static void ram_room_back(const char *step, bool load)
{
    (void)step;
    (void)load;
}
#endif

/* A sync's import, the boot's too, with the database's memory if it finds
   none, loaded again after the scan (reload_after_commit()), which lets go
   of the import's tables */
static int sync_import(void)
{
    const int tracks = itunesdb_import_tracks(true, ram_room_give,
                                              &import_done, &import_total);
    ram_room_note("import");
#ifdef HAVE_TC_RAMCACHE
    ram_kinds_refresh();
#endif
    return tracks;
}

/* Finder's covers imported again without a sync, with the database's
   memory if short: loaded again at once, or with load false only its room
   taken back, the load left to the idle thread (tagcache_ram_pending()), as
   before USB has the disk */
static void covers_import(bool load)
{
    set_import_phase(TAGCACHE_IMPORT_READING);
    itunesdb_import_tracks(false, ram_room_give, &import_done, &import_total);
    ram_room_back("covers", load);
#ifdef HAVE_TC_RAMCACHE
    ram_kinds_refresh();
#endif
}

/* as a boot does for what an older firmware didn't note, then the slides;
   on the thread. load as for covers_import(). */
static void covers_pass(bool load)
{
    cpu_boost(true);
    covers_import(load);
#ifdef ITUNESDB_HAVE_ART
    if (itunesdb_slides_todo())
    {
        import_done = import_total = 0;
        set_import_phase(TAGCACHE_IMPORT_SLIDES);
        itunesdb_make_slides(&import_done, &import_total, check_event_queue);
    }
#endif
    covers_pass_owed = covers_claimed = false;
    set_import_phase(TAGCACHE_IMPORT_NONE);
    cpu_boost(false);
}

/* The computer's artwork is set aside or put back by a menu, not under
   music. No import runs and none can start: asked before the question. */
bool tagcache_covers_can_change(void)
{
    return tc_stat.initialized && import_phase == TAGCACHE_IMPORT_NONE;
}

/* The import is taken before the folder is renamed, so that none other
   starts between: false if one runs. Followed by tagcache_covers_changed(). */
bool tagcache_covers_changing(void)
{
    if (!tagcache_covers_can_change())
        return false;
    covers_claimed = true;
    set_import_phase(TAGCACHE_IMPORT_READING);
    import_kind = TAGCACHE_IMPORT_COVERS_PASS;
    return true;
}

/* changed: the covers' index is made for what is there, on the update's
   screen; else the import taken is let go */
void tagcache_covers_changed(bool changed)
{
    if (!changed)
    {
        covers_claimed = false;
        set_import_phase(TAGCACHE_IMPORT_NONE);
        return;
    }
    /* the marks first, as before any import; then owed, with no yield
       before the post. USB's event, come meanwhile, waits for this while
       the claim is held, and its wait for the disconnection drops the post */
    itunesdb_flush_flags();
    covers_pass_owed = true;
    queue_post(&tagcache_queue, Q_COVERS_CHANGED, 0);
}

/* What a boot does after a sync, for one over Rockbox's own USB mode, which
   doesn't reboot: true when there is an import, which tagcache_get_import()
   then follows. Without a sync, the songs outside Finder's folder are looked
   for, as copied there by hand: FLAC, which Finder doesn't take. Called once
   the computer has let go of the disk. */
/* Q_SYNCED or Q_CHECK_OUTSIDE posted by tagcache_check_sync(), or
   Q_MAKE_SLIDES by tagcache_slides_after_usb(), and not taken yet: USB's
   wait for the disconnection drops one posted before that, and the phase it
   set would stay, no check nor import of a sync running again until a
   reboot. The fingerprint's walk before the post yields, so USB can come
   between. One posted after the disconnection, before this thread ran
   again, is still queued after the wait, and runs next. */
static volatile bool check_owed;
/* The boot's import (Q_IMPORT_ITUNES): after a sync, for a new version's
   pass, a restore set aside, or a database made again as it couldn't be
   read (tagcache_init()). Posted after its reading of iTunesDB and not taken
   yet: a USB connection come during that reading, which reads no events,
   stands before it in the queue, and the session's wait for the
   disconnection dropped it. Its phase stayed, and no import nor check ran
   until the next boot, a sync's neither, nor Cover Flow's slides. */
static volatile bool boot_import_posted;
/* An import owed to the check after USB, which imports as after a sync
   (tagcache_check_sync()): the boot's, its post dropped as above, or one
   whose scan USB cut short, of any kind. One of a sync, a restore or a
   database made again was tried again after USB anyway, iTunesDB still
   differing from its stamp, which those leave; but a new pass over the
   same iTunesDB (itunesdb_pass_due()), as the first boot after an update
   makes, waited for the next boot, which an iPod that sleeps may not come
   to for weeks. Once for each import USB stopped: let go as Q_SYNCED is
   taken, and set again only by a cut of that one, so not an import at
   every connection. */
static volatile bool import_redo;

bool tagcache_check_sync(void)
{
    if (!tc_stat.initialized || import_phase != TAGCACHE_IMPORT_NONE)
        return false;
    /* what USB stopped before this check is this check's to take in */
    usb_stopped_work = false;
    /* a build restoring statistics goes on, also without iTunesDB; and an
       import USB dropped or cut short, also without a library to check */
    if (itunesdb_changed() || import_redo
        || (restore_pending && !(audio_status() & AUDIO_STATUS_PLAY)))
    {
        no_space = false;
        check_owed = true;
        set_import_phase(TAGCACHE_IMPORT_READING);
        import_kind = TAGCACHE_IMPORT_SYNC;
        plays_due = true; /* Q_SYNCED's first */
        queue_post(&tagcache_queue, Q_SYNCED, 0);
        return true;
    }
    if (!tc_stat.ready
#ifdef HAVE_TC_RAMCACHE
        /* from the disk, every name was read and every file looked up, for
           seconds at every connection; in memory, it's loaded first if a
           connection stopped its load */
        || !global_settings.tagcache_ram
#endif
        /* its own pass in the background finds them: the screen waited for
           a scan of the whole disk */
        || global_settings.tagcache_autoupdate
        /* after a plugin, music started meanwhile: a commit would take its
           buffer and stop it. The songs come with the next connection. */
        || (audio_status() & AUDIO_STATUS_PLAY))
        return false;
#ifdef TAGCACHE_FINGERPRINT
    /* Nothing it reads changed since the last check that went through: none
       runs, and no screen comes. Its images' sum is that check's, for the
       covers made after it (itunesdb_covers_images_changed()); and what
       follows a check, on Updating Library's screen should a cache of its
       own be stale, follows as after one (show_library_update()) */
    if (fp_check_skip())
    {
        outside_images = fp_saved.images;
        outside_images_valid = true;
        if (refs_stale && !ram_paths_all())
            queue_post(&tagcache_queue, Q_FILE_REFS, 0);
        return true;
    }
#endif
    import_done = import_total = 0;
    no_space = false;
    check_owed = true;
    set_import_phase(TAGCACHE_IMPORT_CHECKING);
    import_kind = TAGCACHE_IMPORT_CHECK;
    queue_post(&tagcache_queue, Q_CHECK_OUTSIDE, 0);
    return true;
}

/* Cover Flow's slides a making left to finish (itunesdb_slides_owed()), made
   after a USB session on Updating Library's screen, before the library's
   check, as a boot makes them before its own: the USB connection that comes
   as an iPod restarts on the cable after an update stopped the first boot's
   making at once, and the rest waited for the next boot, which on an iPod
   that sleeps can be weeks away, Cover Flow making each cover's slide of
   its frame meanwhile. Not with a sync to take in, whose import makes them
   (Q_IMPORT_ITUNES), nor under music, as no import is. True if begun. */
bool tagcache_slides_after_usb(void)
{
#ifdef ITUNESDB_HAVE_ART
    if (!tc_stat.initialized || import_phase != TAGCACHE_IMPORT_NONE
        || itunesdb_changed() || import_redo || restore_pending
        || (audio_status() & AUDIO_STATUS_PLAY) || !itunesdb_slides_owed())
        return false;
    import_done = import_total = 0;
    check_owed = true;
    set_import_phase(TAGCACHE_IMPORT_SLIDES);
    queue_post(&tagcache_queue, Q_MAKE_SLIDES, 0);
    return true;
#else
    return false;
#endif
}


#ifdef TAGCACHE_SORT_FIELDS
/* Q_RESORT posted and not taken yet: USB's wait for the disconnection drops
   one posted before that, and the phase it set would stay; one posted after
   it is still queued, and runs next */
static volatile bool resort_owed;

/* the database can be sorted again now: not with another import */
static bool resort_can_run(void)
{
    return tc_stat.initialized && tc_stat.ready
           && import_phase == TAGCACHE_IMPORT_NONE;
}

/* The menu language has other alphabets first than the database was sorted
   with, and it can be sorted again now. Else the next boot or Updating
   Library sorts it. */
bool tagcache_language_resort_due(void)
{
    return resort_can_run() && language_first() != sortkey_get_first();
}

/* and Use Sort Fields is otherwise than the database was sorted with, or
   that isn't known, the same */
bool tagcache_sort_fields_resort_due(void)
{
    return resort_can_run() && db_sort_fields != (int)sort_fields_wanted();
}

/* that sort begun, on Updating Library's screen, which tagcache_get_import()
   then follows as after a sync: not under music, whose buffer the commit
   would take. It sorts by the menu language and Use Sort Fields both. */
static bool resort_begin(void)
{
    if (audio_status() & AUDIO_STATUS_PLAY)
        return false;
    import_done = import_total = 0;
    no_space = false;
    resort_owed = true;
    set_import_phase(TAGCACHE_IMPORT_SAVING);
    queue_post(&tagcache_queue, Q_RESORT, 0);
    return true;
}

bool tagcache_resort_for_language(void)
{
    return tagcache_language_resort_due() && resort_begin();
}

bool tagcache_resort_for_sort_fields(void)
{
    return tagcache_sort_fields_resort_due() && resort_begin();
}
#endif /* TAGCACHE_SORT_FIELDS */

static void count_songs(void)
{
    int count = 0;
#ifdef HAVE_TC_RAMCACHE
    if (tc_stat.ramcache)
    {
        tcrc_buffer_lock();
        /* music alone, as Music's lists: every kind reads 0 without the
           kinds in memory, and the lists then have every track too */
        for (int i = 0; i < current_tcmh.tch.entry_count; i++)
            if (!(tcramcache.hdr->indices[i].flag & FLAG_DELETED)
                && ram_kind(i) == 0)
                count++;
        tcrc_buffer_unlock();
        song_count = count;
        return;
    }
#endif
    /* from the disk until the database is in memory, through a buffer
       free between scans and commits */
    struct master_header hdr;
    struct index_entry *entries = (struct index_entry *)tagr_buf;
    /* even: two entries are 208 bytes, thirteen cache lines, so every read
       is a multiple of 16 bytes and starts at a file offset that is one too,
       its whole sectors landing cache-aligned in tagr_buf (aligned itself,
       STORAGE_ALIGN_ATTR), by DMA; with 157 every other read went by PIO */
    const int per = (sizeof(tagr_buf) / sizeof(struct index_entry)) & ~1;
    int fd = open_master_fd(&hdr, false);
    if (fd < 0)
        return;
    int left = hdr.tch.entry_count;
    while (left > 0)
    {
        int n = MIN(left, per);
        if (read_index_entries(fd, entries, n) != (ssize_t)(n * sizeof(struct index_entry)))
            break;
        for (int i = 0; i < n; i++)
            if (!(entries[i].flag & FLAG_DELETED))
                count++;
        left -= n;
        /* the UI goes between them: all of 13000 songs kept it waiting
           200 ms, as a read below its priority waits on the disk */
        yield();
    }
    close(fd);
    if (left == 0)
        song_count = count;
}

#ifdef HAVE_TC_RAMCACHE
/* The files' references from the dircache, at boot, or with an update their
   check. The references are wanted only for files whose paths didn't fit in
   memory, which finds them otherwise: 13000 took 84 s on the iPod, in the
   background at every boot. */
static void check_file_refs(bool auto_update)
{
    if (!auto_update && ram_paths_all())
        return;
    check_deleted_file_refs(auto_update);
}
#endif

/* the names file left in its place by a cut after the master's rename */
static bool names_left(const char *names)
{
    struct tagcache_header h;
    if (db_file_exists(TAGCACHE_FILE_OLD_NAMES))
        return false;
    const int fd = open_db_fd(names, O_RDONLY);
    if (fd < 0)
        return false;
    const bool left = read(fd, &h, sizeof(h)) == sizeof(h)
                      && h.magic != TAGCACHE_MAGIC;
    close(fd);
    return left;
}

/* Boot: set aside a database of another format, its mark, master and names
   in that order. A cut before the master's rename starts again; one after it
   finishes here. */
static bool restore_set_aside(void)
{
    char names[32];
    struct master_header mh;
    snprintf(names, sizeof(names), TAGCACHE_FILE_INDEX, tag_filename);
    int fd = open_db_fd(TAGCACHE_FILE_MASTER, O_RDONLY);
    const bool found = fd >= 0 && old_master(fd, &mh);
    if (fd >= 0)
        close(fd);
    if (found)
    {
        /* while the master is here, none of them is this one's */
        remove_db_file(TAGCACHE_FILE_OLD_MASTER);
        remove_db_file(TAGCACHE_FILE_OLD_NAMES);
        struct restore_mark mark = {
            RESTORE_MAGIC, 0, 0, mh.serial, mh.commitid
        };
        itunesdb_imported_stamp(&mark.db_size, &mark.db_mtime);
        fd = open_db_fd(TAGCACHE_FILE_OLD_MARK, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0)
            return false;
        const bool written = write(fd, &mark, sizeof(mark)) == sizeof(mark);
        if (close(fd) < 0 || !written
            || rename_db_file(TAGCACHE_FILE_MASTER, TAGCACHE_FILE_OLD_MASTER) < 0)
            return false;
        restore_pending = true;
        restore_from = mark;
    }
    else if (!restore_pending || !names_left(names))
        return false;
    itunesdb_state_aside();
    /* without them nothing is restored, but the build goes on */
    rename_db_file(names, TAGCACHE_FILE_OLD_NAMES);
    /* an old-format journal can't be read: drop it */
    commit_undo(NULL);
    remove_scan_files();
    remove_files();
    return true;
}

static void restore_forget(void)
{
    if (!restore_pending)
        return;
    remove_db_file(TAGCACHE_FILE_OLD_MASTER);
    remove_db_file(TAGCACHE_FILE_OLD_NAMES);
    remove_db_file(TAGCACHE_FILE_OLD_MARK);
    remove(ITUNESDB_OLD_STATE);
    restore_pending = false;
}

#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
/* Listening History's phases, in the database's memory with the music
   stopped, as a commit takes it (allocate_tempbuf()): starts of the music
   meanwhile are turned away, the dock's and a car's too */
static bool history_stop(void)
{
    static const long stops[][2] = {
        { Q_STOP_SCAN, Q_STOP_SCAN },
        { SYS_POWEROFF, SYS_POWEROFF },
        { SYS_REBOOT, SYS_REBOOT },
        { Q_SYNCED, Q_SYNCED },
    };
    return history_build_cancelled()
           || queue_peek_ex(&tagcache_queue, NULL, ARRAYLEN(stops) - 1, stops)
           || usb_waits_in_queue();
}

/* the last snapshot's ticks, for Updating Play Counts' line in health.log:
   the memory's taking, then the snapshot; -1 for one not made */
static struct { long memory, snapshot; } snapshot_times;

/* phase A, before a sync's import, or the counts' snapshot after its
   exchange: on Updating Library's screen, as its "plays" phase */
static void history_sync_phase(bool snapshot)
{
    if (snapshot)
        snapshot_times.memory = snapshot_times.snapshot = -1;
    if (!global_settings.listening_history)
        return;
    const int phase = import_phase;
    if (!snapshot)
        set_import_phase(TAGCACHE_IMPORT_PLAYS);
    else /* Scanning External Plays, its memory taken too */
        import_part = IMPORT_PART_HISTORY;
    const long memory_start = current_tick;
    allocate_tempbuf();
    if (snapshot)
        snapshot_times.memory = current_tick - memory_start;
    if (tempbuf_size)
    {
        if (snapshot)
        {
            const long start = current_tick;
            history_snapshot(tempbuf, tempbuf_size, check_event_queue);
            snapshot_times.snapshot = current_tick - start;
        }
        else
            history_phase_a(tempbuf, tempbuf_size, check_event_queue);
        free_tempbuf();
    }
    else
        health_note("history: %s: no memory", snapshot ? "snapshot" : "phase A");
    if (!snapshot)
        set_import_phase(phase);
    else
        import_part = IMPORT_PART_OWN;
}

/* the report, asked for by Listening History's screen with the music
   stopped (history_request()) */
static void history_report(void)
{
    if (!global_settings.listening_history)
    {
        history_build_ended(HISTORY_BUILD_FAILED);
        return;
    }
    /* taken once nothing plays: a start let in before is stopped by the
       memory taken, as for a commit (shrink_callback()) */
    if (audio_status())
    {
        health_note("history: report not made, the music playing");
        history_build_ended(HISTORY_BUILD_FAILED);
        return;
    }
    allocate_tempbuf();
    if (!tempbuf_size)
    {
        health_note("history: report not made, no memory");
        history_build_ended(HISTORY_BUILD_FAILED);
        return;
    }
    cpu_boost(true);
    const int phase = import_phase;
    import_done = import_total = 0;
    set_import_phase(TAGCACHE_IMPORT_HISTORY);
    history_build(tempbuf, tempbuf_size, history_stop, &import_done,
                  &import_total);
    set_import_phase(phase);
    free_tempbuf();
    cpu_boost(false);
}
#endif

/* Updating Play Counts' line in health.log, as the import ends: its parts
   (itunesdb_import_parts()), Finder's files when the sync scanned and they
   were looked for, and Listening History's memory and snapshot when it's
   on; in ms. The phase's whole time is the "library update:" line's */
static void counts_note(bool finder)
{
    static const char * const offers[] = {
        [ITUNESDB_OFFERS_KEPT] = "counts kept",
        [ITUNESDB_OFFERS_READ] = "offers read",
        [ITUNESDB_OFFERS_NONE] = "offers none",
        [ITUNESDB_OFFERS_MADE] = "offers made",
        [ITUNESDB_OFFERS_EVERY] = "offers made over every entry",
        [ITUNESDB_OFFERS_UNKNOWN] = "offers not known",
    };
    struct itunesdb_import_parts p;
    itunesdb_import_parts(&p);
    char line[240];
    int len = 0;
    /* cut at the line's end, as health_note() would */
#define COUNTS_PUT(...) \
    (len += snprintf(line + len, sizeof(line) - len, __VA_ARGS__), \
     len = MIN(len, (int)sizeof(line) - 1))
#define MS(ticks) ((ticks) * 1000 / HZ)
    COUNTS_PUT("counts: import %ld ms", MS(p.ticks));
    if (p.kind == ITUNESDB_IMPORT_NONE)
        COUNTS_PUT(" (pending or its dates not read)");
    else if (p.kind == ITUNESDB_IMPORT_NOTHING_NEW)
        COUNTS_PUT(" (nothing new, %s)", p.stamped ? "stamped" : "not stamped");
    else
    {
        COUNTS_PUT(" (%s", offers[p.offers]);
        if (p.offers_ticks >= 0)
            COUNTS_PUT(" %ld ms", MS(p.offers_ticks));
        if (p.pass_ticks >= 0)
            COUNTS_PUT(", pass %ld over %ld entries, %ld set, %ld removed",
                       MS(p.pass_ticks), p.looked, p.set, p.removed);
        else
            COUNTS_PUT(", pass put off");
        if (p.state_ticks >= 0)
            COUNTS_PUT(", state %ld", MS(p.state_ticks));
        COUNTS_PUT(")");
    }
    if (finder && synced_times.ran)
    {
        COUNTS_PUT(", Finder's files %ld ms", MS(synced_times.ticks));
#if defined(HAVE_DIRCACHE) && defined(HAVE_TC_RAMCACHE)
        COUNTS_PUT(" (walk %ld ms", MS(synced_times.walk));
        if (synced_times.waited > 0)
            COUNTS_PUT(", dircache wait %ld", MS(synced_times.waited));
        COUNTS_PUT(")");
#else
        if (synced_times.waited > 0)
            COUNTS_PUT(" (dircache wait %ld)", MS(synced_times.waited));
#endif
    }
#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
    if (snapshot_times.memory >= 0)
        COUNTS_PUT(", memory %ld ms", MS(snapshot_times.memory));
    if (snapshot_times.snapshot >= 0)
        COUNTS_PUT(", snapshot %ld ms", MS(snapshot_times.snapshot));
#endif
#undef MS
#undef COUNTS_PUT
    health_note("%s", line);
}

static void tagcache_thread(void)
{
    struct queue_event ev;
    bool check_done = false;
    cpu_boost(true);
    commit_recover();
#ifdef TAGCACHE_SORT_FIELDS
    order_first_load();
#endif
    /* If the previous cache build/update was interrupted, commit
     * the changes first in foreground. After a sync the import does,
     * behind its progress screen. One of no new entries, as a sort cut
     * short leaves, has nothing to ask about. */
    bool scan_waits = false; /* still, declined or its commit failed */
    const long waiting = sync_found ? -1 : temp_entries();
    if (waiting == 0)
        remove_scan_files();
    else if (waiting > 0)
    {
        bool now = true;
#if !(defined(__APPLE__) && (CONFIG_PLATFORM & PLATFORM_SDL))
        static const char *lines[] = {ID2P(LANG_TAGCACHE_BUSY),
                                      ID2P(LANG_TAGCACHE_UPDATE)};
        static const struct text_message message = {lines, 2};

        now = gui_syncyesno_run_w_tmo(HZ * 5, YESNO_YES, str(LANG_TAGCACHE),
                                      &message, NULL, NULL) == YESNO_YES;
#endif
        if (now)
        {
            allocate_tempbuf();
            commit();
            free_tempbuf();
        }
        scan_waits = db_file_exists(TAGCACHE_FILE_TEMP);
    }

#ifdef HAVE_TC_RAMCACHE
#ifdef HAVE_EEPROM_SETTINGS
    if (firmware_settings.initialized && firmware_settings.disk_clean
        && global_settings.tagcache_ram)
    {
        check_done = tagcache_dumpload();
    }

    remove_db_file(TAGCACHE_STATEFILE);
#endif /* HAVE_EEPROM_SETTINGS */

    /* Allocate space for the tagcache if found on disk. */
    if (global_settings.tagcache_ram && !tc_stat.ramcache)
        allocate_tagcache();
#endif /* HAVE_TC_RAMCACHE */

    cpu_boost(false);
    tc_stat.initialized = true;

    /* the boot's own work, which Updating Library shows: as tagcache_init()
       announced it, or as the load below finds it */
    bool boot_work = import_phase != TAGCACHE_IMPORT_NONE;
#ifdef HAVE_DIRCACHE
    /* That work after the dircache's build: root_menu() waits for that build
       under the logo before the screen comes, and the build, which yields at
       each entry, ran only between this work's yields, so it lasted as long
       as the work: Cover Flow's slides kept the logo for minutes. Only for
       such work. */
    if (boot_work)
        dircache_wait();
#endif

    if (sync_found)
    {
        /* what playback needs first: it is quick, and the old covers point
           into ithmb files that Finder has rewritten */
#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
        /* the songs played, named while the database and the ids still
           have them */
        history_sync_phase(false);
#endif
        cpu_boost(true);
        import_tracks = sync_import();
        cpu_boost(false);
        boot_import_posted = true;
        queue_post(&tagcache_queue, Q_IMPORT_ITUNES, 0);
    }
    else if (!itunesdb_load_tracks())
    {
        /* what an older firmware didn't note, once: tagcache_init() has put up
           the import's screen for it, but for what only the load finds, as an
           index of covers of an older version; after the dircache, as above */
        set_import_phase(TAGCACHE_IMPORT_READING);
        boot_work = true;
#ifdef HAVE_DIRCACHE
        dircache_wait();
#endif
        itunesdb_import_tracks(false, ram_room_give, &import_done,
                               &import_total);
        /* for the boot's load: this import keeps none of its tables */
        ram_room_back("import", false);
#ifndef ITUNESDB_HAVE_ART
        set_import_phase(TAGCACHE_IMPORT_NONE);
#endif
    }
    /* and Finder's playlists, of a list an older firmware wrote, which lacks
       what the lists go by now, as the smart ones' marks: made again from the
       iTunesDB the last import took in, under the screen tagcache_init() put
       up for them or for a step before or after, which it goes back to. Until
       a list of this version is written, at each boot without a sync, but
       not over an iTunesDB whose playlists couldn't be read. Not while a
       scan's file waits, which the boot asks about first: at a boot without
       one */
    bool playlists_made = false;
    if (!sync_found && waiting <= 0 && itunesdb_playlists_due())
    {
        const int phase = import_phase;
        import_done = import_total = 0;
        set_import_phase(TAGCACHE_IMPORT_PLAYLISTS);
        itunesdb_import_playlists(ram_room_give, &import_done,
                                  &import_total);
        /* for its load below */
        ram_room_back("playlists", false);
        set_import_phase(phase);
        playlists_made = true;
    }

    /* Sorted by older rules, before Sort fields an import took in, as after
       an update, for another menu language's first alphabets, or with Use
       Sort Fields set otherwise, as a change a reboot cut short or another
       import put off leaves: sorted again once, before the menu. After a
       sync, the import's commit does; and not with the scan's file still
       waiting, which the sort would commit too, behind the menu: there was
       no screen for it. */
#ifdef HAVE_TC_RAMCACHE
    bool refs_due = false; /* the check of the files after the load, below */
#endif
    bool committed = !sync_found && !scan_waits && resort_if_stale();
#ifdef TAGCACHE_COMPACT
    /* the deleted entries left out, as the sort's commit does too; loaded
       again after its commit, also one that kept them or failed */
    if (!sync_found && !scan_waits && !committed)
        compact_if_due(&committed);
#endif
    if (committed)
    {
#ifdef HAVE_TC_RAMCACHE
        /* In memory before the screen goes, as after a sync: the boot's menu
           didn't wait for it, and what Updating Library makes then goes
           through all of it, as Cover Flow's albums. The check of the files
           is left to the pass behind the menu, as after the boot's own load:
           without every path in memory, it took more than a minute. */
        const int phase = import_phase;
        set_import_phase(TAGCACHE_IMPORT_LOADING);
        reload_after_commit();
        refs_due = tc_stat.ramcache;
        set_import_phase(phase);
#endif
    }
    /* The screen tagcache_init() put up for it. With Cover Flow's slides,
       kept until their block below ends the boot's work: let go here, the
       screen's check of the songs (library_boot_check()) could begin during
       the rest of that work, to be refused by a step of it begun meanwhile,
       or to go without its fingerprint, the database not in memory yet. */
#ifndef ITUNESDB_HAVE_ART
    if (import_phase == TAGCACHE_IMPORT_SAVING)
        set_import_phase(TAGCACHE_IMPORT_NONE);
#endif
    /* Quick Scroll's letters, unless a commit just noted them */
    if (initials_commit < 0)
        initials_load();

    /* The header check, on the background but at once: the song count and
       an import after a sync wait for it. Also after a commit of the boot's
       that set ready and then failed: playback's first track waits for
       readyvalid (tagtree_buffer_event()), which only a commit that
       succeeds sets, and the audio thread waited for the rest of the boot */
    if (!tc_stat.ready || !tc_stat.readyvalid)
        tagcache_commit_finalize();
#ifdef HAVE_TC_RAMCACHE
    /* After Finder's playlists alone, in memory before the screen goes, as
       after the sort: the boot's menu didn't wait for it under that screen,
       and Updating Library's smart playlists and lists of songs go by it.
       The check of the files is left to the pass behind the menu. */
    if (playlists_made && global_settings.tagcache_ram && !tc_stat.ramcache
        && tc_stat.ready)
    {
        const int phase = import_phase;
        /* kept under the playlists' phase, which Updating Library shows as
           Loading Library while it loads (tagcache_get_step()): as LOADING,
           Updating Library would make Cover Flow's albums and the songs
           again */
        set_import_phase(TAGCACHE_IMPORT_PLAYLISTS);
        load_ramcache();
        refs_due = tc_stat.ramcache;
        set_import_phase(phase);
    }
#else
    (void)playlists_made;
#endif
    /* the screen tagcache_init() put up for them: kept with the slides, as
       the sort's above */
#ifndef ITUNESDB_HAVE_ART
    if (import_phase == TAGCACHE_IMPORT_PLAYLISTS)
        set_import_phase(TAGCACHE_IMPORT_NONE);
#endif

#ifdef ITUNESDB_HAVE_ART
    /* Cover Flow's slides that an import without a sync left to make, or
       one cut short: before the menu, as after a sync */
    if (!sync_found)
    {
        if (itunesdb_slides_todo())
        {
            import_done = import_total = 0;
            set_import_phase(TAGCACHE_IMPORT_SLIDES);
            itunesdb_make_slides(&import_done, &import_total,
                                 check_event_queue);
        }
#ifdef HAVE_TC_RAMCACHE
        /* In memory before the screen goes, as after the sort: root_menu()
           loads it only with no step under way, and Updating Library's steps
           after this go through all of it. After any of the boot's own work,
           also a step announced that had nothing to do after all, still
           under its phase: the screen's check of the songs, begun once that
           goes below (library_boot_check()), has it in memory then, as the
           check's fingerprint needs. Not with USB or a stop waiting, which
           the making stopped for; the check of the files is left to the pass
           behind the menu. */
        if (boot_work && global_settings.tagcache_ram && !tc_stat.ramcache
            && tc_stat.ready && !check_event_queue())
        {
            /* under the load's own bar (load_bar_tag()), as the sort's
               above, and the phase kept back after it. Not under the
               playlists' step, whose bar counts it, nor a check's: Updating
               Library takes those for a library kept as it was
               (library_update_screen()), and the load's phase for one
               changed. Nor with none */
            const int phase = import_phase;
            const bool own_bar = phase != TAGCACHE_IMPORT_NONE
                                 && phase != TAGCACHE_IMPORT_PLAYLISTS
                                 && phase != TAGCACHE_IMPORT_CHECKING;
            if (own_bar)
                set_import_phase(TAGCACHE_IMPORT_LOADING);
            load_ramcache();
            refs_due = tc_stat.ramcache;
            if (own_bar)
                set_import_phase(phase);
        }
#endif
        /* the boot's own work over: its phase let go, the sort's or the
           playlists' kept to here too, also when the import found none to
           make after all. But not the phase of a check of the songs begun
           meanwhile at a boot without such work (root_menu()) */
        if (!check_owed)
            set_import_phase(TAGCACHE_IMPORT_NONE);
    }
#elif !defined(HAVE_DIRCACHE)
    /* no slides and no dircache to wait for: the iPod 4G's simulator */
    (void)boot_work;
#endif
#ifdef HAVE_TC_RAMCACHE
    thread_started = true;
#endif

    while (1)
    {
        run_command_queue(false);
        /* counted as soon as the database is there, from the disk before it
           is in memory: at boot that took loading it and checking every
           file against the dircache first, seconds of "Calculating" */
        if (song_count < 0 && tc_stat.ready && tc_stat.commit_step == 0)
            count_songs();

        queue_wait_w_tmo(&tagcache_queue, &ev, HZ);
        memory_note_due = ev.id == Q_SYNCED || ev.id == Q_IMPORT_ITUNES
                          || (ev.id == Q_CHECK_OUTSIDE && usb_since_check
                              && !outside_noted);
        if (ev.id == Q_CHECK_OUTSIDE)
            usb_since_check = false;
        if (ev.id == Q_SYNCED || ev.id == Q_CHECK_OUTSIDE
            || ev.id == Q_MAKE_SLIDES)
            check_owed = false;
        if (ev.id == Q_IMPORT_ITUNES)
            boot_import_posted = false;
        if (ev.id == Q_SYNCED)
            import_redo = false;
        if (ev.id == Q_IMPORT_CHANGELOG)
            changelog_posted = false;
        if (ev.id == Q_UPDATE)
            update_posted = false;
        if (ev.id == Q_REBUILD)
            rebuild_posted = false;
        update_left_out = false;
#ifdef HAVE_SYNCED_MENU_COVERS
        memset(&synced_failed, 0, sizeof(synced_failed));
#endif

        switch (ev.id)
        {
            case Q_IMPORT_CHANGELOG:
                tagcache_import_changelog();
                break;

            case Q_REBUILD:
                remove_files();
                remove_scan_files();
                tagcache_build();
                break;

            case Q_UPDATE:
                tagcache_build();
#ifdef HAVE_TC_RAMCACHE
                load_ramcache();
#endif
                check_deleted_file_refs(true);
                break ;

            case Q_SYNCED:
                /* as at boot after a sync */
#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
                history_sync_phase(false);
#endif
                cpu_boost(true);
                import_tracks = sync_import();
                cpu_boost(false);
                /* fallthrough */
            case Q_IMPORT_ITUNES:
            {
                /* Finder has synced: the new files first, then what
                   iTunesDB says about them. Cut short, all of it is tried
                   again. By USB: by the check after that session, for a
                   sync, a restore or a database made again, whose iTunesDB
                   still differs from its stamp, and for the pass made again
                   over the same iTunesDB (itunesdb_pass_due()) by
                   import_redo, below. Otherwise, as by switching off: at
                   the next boot. None of the files to look at when the
                   sync changed no song, as one of playlists, plays or
                   ratings alone: the counts only. */
                cpu_boost(true);
#ifdef TAGCACHE_FINGERPRINT
                usb_stopped_pass = false; /* for fp_import_end() */
                const bool unchanged = import_unchanged();
#else
                const bool unchanged = false;
#endif
                if (!unchanged)
                {
                    set_import_phase(TAGCACHE_IMPORT_SCANNING);
                    /* the scan's bar by the songs read, from none: under its
                       own phase, not Reading Library's, whose bar it took
                       back to none before */
                    import_total = import_tracks;
                    import_done = 0;
                }
                /* the scan's and the passes', for the check after it */
                check_failures = 0;
                /* the pass after the load, below, has a part of its bar */
                load_pass_due = !unchanged;
#ifdef TAGCACHE_FINGERPRINT
                if (!(unchanged ? reload_unchanged() : update_and_reload()))
#else
                if (!update_and_reload())
#endif
                {
                    load_pass_due = false;
#ifdef TAGCACHE_FINGERPRINT
                    fp_pending_valid = false; /* the sums are no check's */
#endif
                    /* its scan stopped for USB, whose event waits behind
                       this: the check after that session imports again.
                       Not for a commit put off or the disk full, which
                       wait for the next import */
                    if (scan_cut_short && usb_stopped_work)
                    {
                        import_redo = true;
                        health_note("library update: the import, its scan"
                                    " cut short by USB, owed to the check"
                                    " after it");
                    }
                    set_import_phase(TAGCACHE_IMPORT_NONE);
                    cpu_boost(false);
                    break;
                }
                if (!unchanged)
                {
                    const long pass_start = current_tick;
                    check_skips_synced = true;
                    check_deleted_file_refs(true);
                    check_skips_synced = false;
                    if (import_phase == TAGCACHE_IMPORT_LOADING)
                        load_times.pass += current_tick - pass_start;
                }
                load_pass_due = false;
                import_done = import_total = 0;
                set_import_phase(TAGCACHE_IMPORT_COUNTS);
                bool imported = false;
                const bool waiting = db_file_exists(TAGCACHE_FILE_TEMP);
                /* the import is tried again on the next boot otherwise */
                if (!waiting
#ifdef HAVE_SYNCED_MENU_COVERS
                    /* marked before the stamp: a cut between leaves the
                       import to do again */
                    && itunesdb_covers_old_lag(update_left_out,
                                               synced_failed_sum(),
                                               synced_failed.first)
#endif
                    )
                {
                    imported = true;
                    itunesdb_import(ram_room_give);
                    /* in memory again for the steps after, as the
                       fingerprint's check wants it */
                    ram_room_back("counts", true);
                    /* and those of Finder's songs iTunesDB still lists */
                    if (!unchanged)
                        check_synced_files();
                    /* a place the pass took from the Mac, for the lists */
                    states_generation++;
                    /* itunesdb.dat now matches, or there's no iTunesDB:
                       the statistics are all back; but not those of songs
                       left out for want of memory, which a restore keeps
                       for an import that adds them before the next boot:
                       tagcache_init() forgets it then */
                    if (!itunesdb_changed() && !update_left_out)
                        restore_forget();
#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
                    /* the plays the Mac made since the last sync */
                    history_sync_phase(true);
#endif
                    /* the live smart playlists worked out again, by the
                       counts just in, as each next opens */
                    smart_forget();
                    counts_note(!unchanged);
                }
                else if (waiting)
                    health_note("import not completed: scan file waiting %s",
                                tc_stat.commit_delayed ?
                                "for its commit, put off for memory or cancelled"
                                : "though its commit was not put off");
#ifdef ITUNESDB_HAVE_ART
                /* The index of Finder's covers the import found no memory
                   for, given all there was: made in this Updating Library,
                   now that the scan has let go of the import's tables.
                   Before the fingerprint, which sums the files it writes */
                if (itunesdb_covers_short())
                {
                    if (!check_event_queue())
                        covers_import(true);
                    else /* after that USB session, as one cut short */
                        import_redo = true;
                }
                /* the slides of the new covers, ready for Cover Flow */
                import_done = import_total = 0;
                set_import_phase(TAGCACHE_IMPORT_COVERS);
                itunesdb_make_slides(&import_done, &import_total,
                                     check_event_queue);
#endif
#ifdef TAGCACHE_FINGERPRINT
                /* and the check of the songs outside Finder's folder, on
                   this screen, as the next boot or USB would run it: its
                   fingerprint saved, they find nothing changed. Saved at
                   once when it would find nothing */
                if (unchanged)
                {
                    if (imported)
                        fp_import_end();
                    else
                        fp_pending_valid = false;
                }
                else if (imported
                         && fp_chain_due(!check_failures && !update_left_out
                                         && !walk_too_deep && !walk_loops))
                    check_outside();
#else
                (void)imported;
#endif
                set_import_phase(TAGCACHE_IMPORT_NONE);
                cpu_boost(false);
                break ;
            }

            case Q_COVERS_CHANGED:
                /* unless USB, come first, has had it made */
                if (covers_pass_owed)
                    covers_pass(true);
                break ;

#ifdef ITUNESDB_HAVE_ART
            case Q_MAKE_SLIDES:
                /* under the phase tagcache_slides_after_usb() set: a stop
                   leaves the rest for after that USB session, or the next
                   boot */
                itunesdb_make_slides(&import_done, &import_total,
                                     check_event_queue);
                set_import_phase(TAGCACHE_IMPORT_NONE);
                break ;
#endif

            case Q_CHECK_OUTSIDE:
                check_outside();
                set_import_phase(TAGCACHE_IMPORT_NONE);
                break ;

#ifdef HAVE_TC_RAMCACHE
            case Q_FILE_REFS:
                if (refs_stale && tc_stat.ramcache
                    && global_settings.tagcache_ram == TAGCACHE_RAM_ON)
                    check_file_refs(false);
                break ;
#endif

#if defined(HAVE_LISTENING_HISTORY) && !defined(__PCTOOL__)
            case Q_HISTORY_BUILD:
                history_report();
                break ;
#endif

#ifdef TAGCACHE_SORT_FIELDS
            case Q_RESORT:
                /* for the menu language or Use Sort Fields, as after a
                   sync: in memory again before the screen goes, for the
                   caches made then. Owed whenever it is taken: the post-USB
                   block lets go only of a post the wait dropped, and leaves
                   one still queued owed. The test is a guard only */
                if (!resort_owed)
                    break;
                resort_owed = false;
                cpu_boost(true);
                if (resort_if_stale())
                {
                    set_import_phase(TAGCACHE_IMPORT_LOADING);
#ifdef HAVE_TC_RAMCACHE
                    reload_after_commit();
                    if (!tc_stat.ready)
                        tagcache_commit_finalize();
#endif
                }
                set_import_phase(TAGCACHE_IMPORT_NONE);
                cpu_boost(false);
                break ;
#endif

            case Q_START_SCAN:
                check_done = false;
                /* fallthrough */
            case Q_LOAD_RAM: /* the idle second's pass at once */
            case SYS_TIMEOUT:
#ifdef HAVE_TC_RAMCACHE
                /* lists wait for it, so it loads even after the check: as
                   when a commit unloaded it after that */
                if (check_done && tagcache_ram_pending())
                {
                    load_ramcache();
                    if (global_settings.tagcache_ram == TAGCACHE_RAM_ON)
                        check_file_refs(false);
                    break;
                }
#endif
                if (check_done || !tc_stat.ready)
                    break ;

#ifdef HAVE_TC_RAMCACHE
                /* loaded now, or by the boot's sort, which left this to do
                   after it, in the same order */
                if ((!tc_stat.ramcache || refs_due)
                    && global_settings.tagcache_ram)
                {
                    if (!tc_stat.ramcache)
                        load_ramcache();
                    refs_due = false;
                    if (global_settings.tagcache_ram == TAGCACHE_RAM_ON)
                        check_file_refs(global_settings.tagcache_autoupdate);
                    if (tc_stat.ramcache && global_settings.tagcache_autoupdate)
                        tagcache_build();
                }
                else
#endif /* HAVE_RC_RAMCACHE */
                if (global_settings.tagcache_autoupdate)
                {
                    tagcache_build();

                    /* This will be very slow unless dircache is enabled
                       or target is flash based, but do it anyway for
                       consistency. */
                    check_deleted_file_refs(true);
                }

                logf("tagcache check done");

                check_done = true;
                break ;

            case Q_STOP_SCAN:
                break ;

            case SYS_POWEROFF:
            case SYS_REBOOT:
                break ;

            case SYS_USB_CONNECTED:
                logf("USB: TagCache");
                /* one already over, read only after it ended, as after the
                   boot's reading of iTunesDB, which reads no events: no
                   session, nothing written for it nor waited for, and its
                   SYS_USB_DISCONNECTED, behind it in the queue, let go as
                   every event this switch has no case for. Work it stopped
                   is owed to the library's check as the main menu shows:
                   misc.c owes it too, but may have read the connection over
                   before usb_waits_in_queue() noted the stop */
                if (!usb_handover_wanted())
                {
                    if (usb_stopped_work)
                        library_update_after_usb();
                    break;
                }
                /* what was played and rated since the last sync, for Finder
                   to take in before the disk is handed over; the computer
                   waits for it, so at full speed. The song playing counts too:
                   playback stops as USB connects, and its play is noted once
                   its fade-out is over, which was after Play Counts was
                   written, so that it came a sync late or not at all */
                cpu_boost(true);
                /* The artwork a menu is renaming, or has: its covers' index
                   first, so that the computer doesn't get the disk with an
                   index of the folder that moved. The menu's thread doesn't
                   read its queue from the claim to the screen, and says
                   within moments whether the folder moved. */
                for (int wait = 0; wait < 5 * HZ && covers_claimed
                     && !covers_pass_owed; wait++)
                    sleep(1);
                if (covers_pass_owed)
                    covers_pass(false);
                /* the stop notes the play before the status drops; 3 s was
                   short of a disk spinning up for the track the audio thread
                   was opening. Still bounded, for a stop that waited on this
                   thread would hold USB up for good. */
                for (int wait = 0; wait < 10 * HZ
                     && (audio_status() & AUDIO_STATUS_PLAY); wait += HZ / 20)
                    sleep(HZ / 20);
                run_command_queue(true);
                /* the marks made on the iPod, for the import after the sync */
                itunesdb_flush_flags();
                itunesdb_write_playcounts();
                /* and for Last.fm and Listening History, the song that
                   stopped as well */
                scrobbler_flush();
                history_flush();
#ifdef HAVE_LISTENING_HISTORY
                /* a report asked for after USB came, not to be made: the
                   queue's posts are let go until it goes */
                history_build_dropped();
#endif
                cpu_boost(false);
#ifdef HAVE_TC_RAMCACHE
                refs_stale = true;
#endif
                usb_acknowledge(SYS_USB_CONNECTED_ACK, ev.data);
                usb_wait_for_disconnect(&tagcache_queue);
#ifdef HAVE_LISTENING_HISTORY
                /* and one asked for as the USB began, let go meanwhile */
                history_build_dropped();
#endif
                usb_since_check = true;
                /* No library, its making put off for want of memory and its
                   files dropped: the songs may be fewer now, and Music asks
                   to make it again, as after a boot (root_menu.c). Here, not
                   in tagcache_check_sync(), which the boot calls too: it'd
                   ask at once again after the boot's own commit. */
                if (!tc_stat.ready && commit_no_memory
                    && !db_file_exists(TAGCACHE_FILE_MASTER))
                {
                    tc_stat.commit_delayed = false;
                    commit_no_memory = false;
                    processed_dir_count = 0;
                }
                /* owed after all, the menu's word come late: its post was
                   dropped by the wait. A sync of that connection is taken
                   in as the menu shows next. */
                if (covers_pass_owed)
                {
                    covers_pass(true);
                    if (itunesdb_changed())
                        library_update_after_usb();
                }
                /* and a check or an import of a sync, or the slides before
                   a check, its post dropped too: its phase let go, and the
                   check after USB, owed to the main menu should this
                   session's own work have found the phase still set, runs
                   it. A post still queued was made after the disconnection,
                   by the check after USB (usb_after_work()) come before this
                   thread ran again: not dropped, it runs next, under its
                   screen. Let go, that screen left at once and the check ran
                   behind the menu. */
                static const long check_posts[][2] = {
                    { Q_SYNCED, Q_SYNCED },
                    { Q_CHECK_OUTSIDE, Q_CHECK_OUTSIDE },
                    { Q_MAKE_SLIDES, Q_MAKE_SLIDES },
                };
                if (check_owed
                    && !queue_peek_ex(&tagcache_queue, NULL,
                                      ARRAYLEN(check_posts) - 1, check_posts))
                {
                    /* named by the phase set with the post */
                    const int was = import_phase;
                    check_owed = false;
                    set_import_phase(TAGCACHE_IMPORT_NONE);
                    library_update_after_usb();
                    health_note("%s: its post dropped by USB, owed to the"
                                " menu",
                                was == TAGCACHE_IMPORT_SLIDES
                                ? "library update: Cover Flow's slides"
                                : was == TAGCACHE_IMPORT_READING
                                ? "library update: the import"
                                : "library check");
                }
                /* and the boot's import, as the same check's sync */
                if (boot_import_posted
                    && !queue_peek_ex(&tagcache_queue, NULL, 0,
                                      QPEEK_FILTER1(Q_IMPORT_ITUNES)))
                {
                    boot_import_posted = false;
                    import_redo = true;
                    set_import_phase(TAGCACHE_IMPORT_NONE);
                    library_update_after_usb();
                    health_note("library update: the boot's import, its post"
                                " dropped by USB, owed to the menu");
                }
#ifdef TAGCACHE_SORT_FIELDS
                /* and the sort for the menu language or Use Sort Fields,
                   its post dropped too: its phase let go, the check after
                   USB sorts it, as the menu shows next. One still queued
                   runs next, as above */
                if (resort_owed
                    && !queue_peek_ex(&tagcache_queue, NULL, 0,
                                      QPEEK_FILTER1(Q_RESORT)))
                {
                    resort_owed = false;
                    set_import_phase(TAGCACHE_IMPORT_NONE);
                    library_update_after_usb();
                }
#endif
                /* and the posts that set nothing to wait on, whose work
                   nothing else does (changelog_posted): posted again, as
                   they were. One still queued runs next, as above */
                static const struct {
                    volatile bool *posted;
                    long id;
                    const char *what;
                } reposts[] = {
                    { &changelog_posted, Q_IMPORT_CHANGELOG,
                      "the changelog's statistics" },
                    { &update_posted, Q_UPDATE, "the update" },
                    { &rebuild_posted, Q_REBUILD, "the rebuild" },
                };
                for (size_t i = 0; i < ARRAYLEN(reposts); i++)
                {
                    if (*reposts[i].posted
                        && !queue_peek_ex(&tagcache_queue, NULL, 0,
                                          QPEEK_FILTER1(reposts[i].id)))
                    {
                        queue_post(&tagcache_queue, reposts[i].id, 0);
                        health_note("library update: %s, its post dropped"
                                    " by USB, posted again", reposts[i].what);
                    }
                }
                break ;
        }
    }
}

bool tagcache_prepare_shutdown(void)
{
    if (tagcache_get_commit_step() > 0)
        return false;

    tagcache_stop_scan();
    while (read_lock || write_lock)
        sleep(1);

    return true;
}

void tagcache_shutdown(void)
{
    /* Flush the command queue. */
    run_command_queue(true);
    itunesdb_flush_flags();
#ifdef TAGCACHE_COMPACT
    /* the entries deleted since the last commit, for the next boot's
       (compact_boot_due()) */
    dead_mark_write(current_tcmh.commitid, current_tcmh.tch.entry_count);
#endif

#if defined(HAVE_EEPROM_SETTINGS) && defined(HAVE_TC_RAMCACHE)
    if (tc_stat.ramcache)
        tagcache_dumpsave();
#endif
}

void tagcache_remove_statefile(void)
{
    remove_db_file(TAGCACHE_STATEFILE);
}

static int get_progress(void)
{
    int total_count = -1;

#ifdef HAVE_DIRCACHE
    struct dircache_info dcinfo;
    dircache_get_info(&dcinfo);
    if (dcinfo.status != DIRCACHE_IDLE &&
        ((!tc_stat.ramcache) || current_tcmh.tch.entry_count == 0))
    {
        total_count = dcinfo.entry_count;
    }
    else
#endif /* HAVE_DIRCACHE */
#ifdef HAVE_TC_RAMCACHE
    {
        if (tcramcache.hdr && tc_stat.ramcache)
            total_count = current_tcmh.tch.entry_count;
    }
#endif /* HAVE_TC_RAMCACHE */

    if (total_count < 0)
        return -1;
    else if (total_count == 0)
        return 0;
    else if (processed_dir_count > total_count)
        return 100;
    else
        return processed_dir_count * 100 / total_count;
}

struct tagcache_stat* tagcache_get_stat(void)
{
    tc_stat.total_entries = current_tcmh.tch.entry_count;
    tc_stat.progress = get_progress();
    tc_stat.processed_entries = processed_dir_count;

    return &tc_stat;
}

void tagcache_start_scan(void)
{
    queue_post(&tagcache_queue, Q_START_SCAN, 0);
}

bool tagcache_update(void)
{
    if (!tc_stat.ready)
        return false;

    update_posted = true;
    queue_post(&tagcache_queue, Q_UPDATE, 0);
    return false;
}

bool tagcache_rebuild(void)
{
    rebuild_posted = true;
    queue_post(&tagcache_queue, Q_REBUILD, 0);
    return false;
}

void tagcache_stop_scan(void)
{
    queue_post(&tagcache_queue, Q_STOP_SCAN, 0);
}

#endif /* !__PCTOOL__ */


void tagcache_init(void)
{
    memset(&tc_stat, 0, sizeof(struct tagcache_stat));
    memset(&current_tcmh, 0, sizeof(struct master_header));
    filenametag_fd = -1;
    write_lock = read_lock = 0;

#ifndef __PCTOOL__
    strmemccpy(tc_stat.db_path, global_settings.tagcache_db_path,
               sizeof(tc_stat.db_path));
    {
        struct master_header master;
        const int fd = open_master_fd(&master, false);
        if (fd >= 0)
        {
            boot_commitid = master.commitid;
            close(fd);
        }
    }
    /* known before the thread starts, for the progress screen */
    /* or as after one, for the pass that sets every song's dates */
    sync_found = itunesdb_changed() || itunesdb_pass_due();
    restore_read_mark();
    if (restore_set_aside())
        sync_found = true;
    else if (restore_pending)
    {
        struct master_header master;
        const int fd = open_master_fd(&master, false);
        if (fd >= 0)
            close(fd);
        /* only with this format's master is itunesdb.dat the import's: the
           build goes on until then, also without iTunesDB */
        if (fd >= 0 && !sync_found && itunesdb_exists())
            restore_forget();
        else
        {
            /* the old firmware's, left by a cut in the set-aside */
            if (fd < 0)
                itunesdb_state_aside();
            sync_found = true;
        }
    }
    /* a database that can't be read, or none, is made again from iTunesDB
       as after a sync; but for one in a commit that was cut short, which the
       thread is yet to put right */
    if (!sync_found && itunesdb_exists()
        && !db_file_exists(TAGCACHE_FILE_JOURNAL))
    {
        struct master_header master;
        int fd = open_master_fd(&master, false);
        if (fd >= 0)
            close(fd);
        else
        {
            remove_files();
            sync_found = true;
        }
    }
    if (sync_found || !itunesdb_gains_ready() || !itunesdb_sort_ready()
        || !itunesdb_flags_ready() || !itunesdb_notes_ready()
#ifdef ITUNESDB_HAVE_ART
        || !itunesdb_large_art_ready() || itunesdb_art_orphaned()
#endif
        )
    {
        set_import_phase(TAGCACHE_IMPORT_READING);
        if (sync_found)
        {
            import_kind = TAGCACHE_IMPORT_SYNC;
            plays_due = true; /* the thread's first */
        }
    }
#ifdef ITUNESDB_HAVE_ART
    else if (itunesdb_slides_todo())
        set_import_phase(TAGCACHE_IMPORT_SLIDES);
#endif
    /* the database to sort again, under the screen, but for a scan's file
       waiting, which the boot asks about first and whose commit sorts it */
    else if (temp_entries() <= 0 && order_stale())
        set_import_phase(TAGCACHE_IMPORT_SAVING);
#ifdef TAGCACHE_COMPACT
    /* and one with deleted entries to leave out, as an older firmware kept
       them, which the thread's start does */
    else if (temp_entries() <= 0 && compact_boot_due())
        set_import_phase(TAGCACHE_IMPORT_SAVING);
#endif
    /* Finder's playlists made again, of a list an older firmware wrote; but
       for a scan's file waiting, as above */
    else if (temp_entries() <= 0 && itunesdb_playlists_due())
        set_import_phase(TAGCACHE_IMPORT_PLAYLISTS);
    /* before the thread's first scan */
    scan_guard_boot();
#ifdef TAGCACHE_FINGERPRINT
    /* the library check's, read now, not as each check is decided */
    fp_load();
#endif
    mutex_init(&command_queue_mutex);
    queue_init(&tagcache_queue, true);
    create_thread(tagcache_thread, tagcache_stack,
                  sizeof(tagcache_stack), 0, tagcache_thread_name
                  IF_PRIO(, PRIORITY_BACKGROUND)
                  IF_COP(, CPU));
#else
    /* use default DB path */
    strcpy(tc_stat.db_path, ROCKBOX_DIR);
    tc_stat.initialized = true;
    allocate_tempbuf();
    commit();
    free_tempbuf();
    tc_stat.ready = check_all_headers();
#endif
}

#ifdef __PCTOOL__
void tagcache_reverse_scan(void)
{
    logf("Checking for deleted files");
    check_deleted_file_refs(true);
}
#endif

bool tagcache_search_would_wait(void)
{
    return read_lock > 0 || tc_stat.commit_step > 0;
}

bool tagcache_is_initialized(void)
{
    return tc_stat.initialized;
}
bool tagcache_is_fully_initialized(void)
{
    return tc_stat.readyvalid;
}
bool tagcache_is_usable(void)
{
    return tc_stat.initialized && tc_stat.ready;
}
#ifdef HAVE_TC_RAMCACHE
bool tagcache_is_in_ram(void)
{
    return tc_stat.ramcache;
}

/* to be in memory in a moment: room made for it at the start, and its loading
   left only for the database's thread to be idle a second, as after Updating
   Library. Not during an import, which holds it back for its whole length.
   Before that start, which finds whether there's one to load, as good as. */
bool tagcache_ram_pending(void)
{
    if (!thread_started) /* but for an import, which loads it itself */
        return global_settings.tagcache_ram
               && import_phase == TAGCACHE_IMPORT_NONE;
    return global_settings.tagcache_ram && tcramcache.hdr && !tc_stat.ramcache
           && tc_stat.ready && import_phase == TAGCACHE_IMPORT_NONE;
}

#ifndef __PCTOOL__
/* loaded now rather than once its thread has been idle a second, as the
   boot logo waits for it; once loaded, or its first look done, nothing */
void tagcache_ram_load_now(void)
{
    queue_post(&tagcache_queue, Q_LOAD_RAM, 0);
}
#endif
#endif
int tagcache_get_commit_step(void)
{
    return tc_stat.commit_step;
}
int tagcache_get_commitid(void)
{
    return current_tcmh.commitid;
}

#ifndef __PCTOOL__
int tagcache_boot_commitid(void)
{
    return boot_commitid;
}
#endif

#ifdef HAVE_TC_RAMCACHE
unsigned long tagcache_entries_generation(void)
{
    return tc_stat.ready && tc_stat.ramcache && tc_stat.commit_step <= 0
           ? entries_generation : 0;
}

bool tagcache_for_each_track(void (*f)(int idx_id, const int32_t *tag_seek,
                                       void *data),
                             void *data)
{
    if (!tc_stat.ramcache)
        return false;
    tcrc_buffer_lock(); /* the entries are movable */
    for (int i = 0; i < current_tcmh.tch.entry_count; i++)
    {
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        if (!(idx->flag & FLAG_DELETED))
            f(i, idx->tag_seek, data);
    }
    tcrc_buffer_unlock();
    return true;
}

/* The same, the other threads let run every 2048 entries: on an iPod of
   13,000 songs, 18,000 entries, two such passes and the albums' artists held
   the CPU 95 ms (music_search.c). Commits held off for it (tagcache_hold()),
   which would take the memory it reads; the memory held still. f still
   mustn't yield, and what it writes no other thread may read until the
   pass is over. */
bool tagcache_for_each_track_yielding(void (*f)(int idx_id,
                                                const int32_t *tag_seek,
                                                void *data),
                                      void *data)
{
    if (!tc_stat.ramcache || !tagcache_hold())
        return false;
    const unsigned int loaded = ramcache_generation;
    bool whole = true;
    tcrc_buffer_lock();
    for (int i = 0; i < current_tcmh.tch.entry_count; i++)
    {
        if ((i & 2047) == 2047)
        {
            library_update_poll();
            yield();
            /* let go meanwhile, as by a reload of the cache or a rebuild,
               which the hold doesn't keep off: the pass isn't whole */
            if (!tc_stat.ramcache || ramcache_generation != loaded)
            {
                whole = false;
                break;
            }
        }
        const struct index_entry *idx = &tcramcache.hdr->indices[i];
        if (!(idx->flag & FLAG_DELETED))
            f(i, idx->tag_seek, data);
    }
    tcrc_buffer_unlock();
    tagcache_release();
    return whole;
}

bool tagcache_tag_string(int tag, int32_t seek, char *buf, size_t size)
{
    /* copied without a yield, as retrieve() reads it: the memory moves
       only as some is taken */
    if (!tc_stat.ramcache || seek < 0 || tag < 0 || tag >= TAG_COUNT
        || TAGCACHE_IS_NUMERIC(tag) || tag == tag_filename
        || !tcramcache.hdr->tags[tag])
        return false;
    /* A seek kept in another file, as list_artists.dat's are, might be any
       number: taken only on a whole word within the tag's strings, as each
       of their entries starts on one, and the string it names read within
       them too */
    const struct tagcache_header *tch =
        (const struct tagcache_header *)tcramcache.hdr->tags[tag];
    const int32_t head = sizeof(*tch), entry = sizeof(struct tagfile_entry);
    if (tch->datasize < 0 || seek < head || (seek & 3)
        || seek - head > tch->datasize - entry)
        return false;
    const struct tagfile_entry *ep =
        (const struct tagfile_entry *)&tcramcache.hdr->tags[tag][seek];
    if (ep->tag_length <= 0
        || ep->tag_length > tch->datasize - (seek - head) - entry)
        return false;
    if (ep->tag_length >= (int32_t)sizeof(UNTAGGED)
        && !memcmp(ep->tag_data, UNTAGGED, sizeof(UNTAGGED)))
        return false;
    strmemccpy(buf, ep->tag_data, MIN(size, (size_t)ep->tag_length));
    return true;
}

uint64_t tagcache_tag_file_hash(int tag)
{
    /* each tag's, as of the entries' generation, which a change of the
       strings in memory raises too */
    static struct {
        unsigned long generation;
        uint64_t hash;
    } kept[TAG_COUNT];
    if (!tc_stat.ramcache || tag < 0 || tag >= TAG_COUNT
        || TAGCACHE_IS_NUMERIC(tag) || tag == tag_filename
        || !tcramcache.hdr->tags[tag])
        return 0;
    if (kept[tag].generation == entries_generation)
        return kept[tag].hash;
    const struct tagcache_header *tch =
        (const struct tagcache_header *)tcramcache.hdr->tags[tag];
    if (tch->datasize < 0)
        return 0;
    /* the entries are whole words, as the file pads them
       (TAGFILE_ENTRY_CHUNK_LENGTH), and in memory where they are in it */
    const uint32_t *w = (const uint32_t *)tch;
    const size_t words = (sizeof(*tch) + (size_t)tch->datasize) / 4;
    uint64_t h = 0xcbf29ce484222325ull ^ words;
    for (size_t i = 0; i < words; i++)
        h = (h ^ w[i]) * 0x100000001b3ull;
    kept[tag].generation = entries_generation;
    kept[tag].hash = h;
    return h;
}
#endif

#ifdef HAVE_TC_RAMCACHE
bool tagcache_for_each_track_on_disk(void (*f)(int idx_id,
                                               const int32_t *tag_seek,
                                               void *data),
                                     void *data)
{
    if (!tagcache_hold())
        return false;
    struct master_header hdr;
    const int fd = open_master_fd(&hdr, false);
    const int count = fd >= 0 ? hdr.tch.entry_count : 0;
    bool ok = fd >= 0;
    /* on the caller's stack, a few at a time: the main thread's has room */
    struct index_entry block[8];
    for (int i = 0; ok && i < count; )
    {
        const int n = MIN((int)ARRAYLEN(block), count - i);
        ok = read_index_entries(fd, block, n)
             == (ssize_t)(n * sizeof(block[0]));
        for (int k = 0; ok && k < n; k++, i++)
        {
            if (!(block[k].flag & FLAG_DELETED))
                f(i, block[k].tag_seek, data);
        }
    }
    if (fd >= 0)
        close(fd);
    tagcache_release();
    return ok;
}
#endif

int tagcache_get_max_commit_step(void)
{
    return (int)(SORTED_TAGS_COUNT)+1;
}
#endif /*!defined(PLUGIN)*/
