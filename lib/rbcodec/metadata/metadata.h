/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2005 Dave Chapman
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

#ifndef _METADATA_H
#define _METADATA_H

#include "platform.h"

#define METADATA_EXCLUDE_ID3_PATH  (0x01) /* don't copy filename path to the id3 path buffer */
#define METADATA_CLOSE_FD_ON_EXIT  (0x02) /* close the filedescriptor when finished */
#define METADATA_EXCLUDE_NORMALIZE (0x04) /* don't normalize id3 text entries */
#define METADATA_SORT_FIELDS       (0x08) /* read the Sort fields too */
#define METADATA_COPYRIGHT         (0x10) /* read the copyright too */
#define METADATA_ALL_GENRES        (0x20) /* every genre value, "; " between */
/* Audio file types. */
/* NOTE: The values of the AFMT_* items are used for the %fc tag in the WPS
         - so new entries MUST be added to the end to maintain compatibility.
 */
enum
{
    AFMT_UNKNOWN = 0,  /* Unknown file format */

    /* start formats */
    AFMT_MPA_L1,       /* MPEG Audio layer 1 */
    AFMT_MPA_L2,       /* MPEG Audio layer 2 */
    AFMT_MPA_L3,       /* MPEG Audio layer 3 */

    AFMT_AIFF,         /* Audio Interchange File Format */
    AFMT_PCM_WAV,      /* Uncompressed PCM in a WAV file */
    AFMT_OGG_VORBIS,   /* Ogg Vorbis */
    AFMT_FLAC,         /* FLAC */
    AFMT_MPC_SV7,      /* Musepack SV7 */
    AFMT_A52,          /* A/52 (aka AC3) audio */
    AFMT_WAVPACK,      /* WavPack */
    AFMT_MP4_ALAC,     /* Apple Lossless Audio Codec */
    AFMT_MP4_AAC,      /* Advanced Audio Coding (AAC) in M4A container */
    AFMT_SHN,          /* Shorten */
    AFMT_SID,          /* SID File Format */
    AFMT_ADX,          /* ADX File Format */
    AFMT_NSF,          /* NESM (NES Sound Format) */
    AFMT_SPEEX,        /* Ogg Speex speech */
    AFMT_SPC,          /* SPC700 save state */
    AFMT_APE,          /* Monkey's Audio (APE) */
    AFMT_WMA,          /* WMAV1/V2 in ASF */
    AFMT_WMAPRO,       /* WMA Professional in ASF */
    AFMT_MOD,          /* Amiga MOD File Format */
    AFMT_SAP,          /* Atari 8Bit SAP Format */
    AFMT_RM_COOK,      /* Cook in RM/RA */
    AFMT_RM_AAC,       /* AAC in RM/RA */
    AFMT_RM_AC3,       /* AC3 in RM/RA */
    AFMT_RM_ATRAC3,    /* ATRAC3 in RM/RA */
    AFMT_CMC,          /* Atari 8bit cmc format */
    AFMT_CM3,          /* Atari 8bit cm3 format */
    AFMT_CMR,          /* Atari 8bit cmr format */
    AFMT_CMS,          /* Atari 8bit cms format */
    AFMT_DMC,          /* Atari 8bit dmc format */
    AFMT_DLT,          /* Atari 8bit dlt format */
    AFMT_MPT,          /* Atari 8bit mpt format */
    AFMT_MPD,          /* Atari 8bit mpd format */
    AFMT_RMT,          /* Atari 8bit rmt format */
    AFMT_TMC,          /* Atari 8bit tmc format */
    AFMT_TM8,          /* Atari 8bit tm8 format */
    AFMT_TM2,          /* Atari 8bit tm2 format */
    AFMT_OMA_ATRAC3,   /* Atrac3 in Sony OMA container */
    AFMT_SMAF,         /* SMAF */
    AFMT_AU,           /* Sun Audio file */
    AFMT_VOX,          /* VOX */
    AFMT_WAVE64,       /* Wave64 */
    AFMT_TTA,          /* True Audio */
    AFMT_WMAVOICE,     /* WMA Voice in ASF */
    AFMT_MPC_SV8,      /* Musepack SV8 */
    AFMT_MP4_AAC_HE,   /* Advanced Audio Coding (AAC-HE) in M4A container */
    AFMT_AY,             /* AY (ZX Spectrum, Amstrad CPC Sound Format) */
#ifdef HAVE_FPU
    AFMT_VTX,            /* VTX (ZX Spectrum Sound Format) */
#endif
    AFMT_GBS,          /* GBS (Game Boy Sound Format) */
    AFMT_HES,          /* HES (Hudson Entertainment System Sound Format) */
    AFMT_SGC,          /* SGC (Sega Master System, Game Gear, Coleco Vision Sound Format) */
    AFMT_VGM,         /* VGM (Video Game Music Format) */
    AFMT_KSS,          /* KSS (MSX computer KSS Music File) */
    AFMT_OPUS,         /* Opus (see http://www.opus-codec.org ) */
    AFMT_AAC_BSF,
    AFMT_DSD,

    /* add new formats at any index above this line to have a sensible order -
       specified array index inits are used */
    /* format arrays defined in id3.c */

    AFMT_NUM_CODECS,

#if defined(HAVE_RECORDING)
    /* masks to decompose parts */
    CODEC_AFMT_MASK    = 0x0fff,
    CODEC_TYPE_MASK    = 0x7000,

    /* switch for specifying codec type when requesting a filename */
    CODEC_TYPE_DECODER = (0 << 12), /* default */
    CODEC_TYPE_ENCODER = (1 << 12),
#endif /* defined(HAVE_RECORDING) */
};

#if (CONFIG_PLATFORM & PLATFORM_ANDROID)
#define CODEC_EXTENSION "so"
#define CODEC_PREFIX "lib"
#else
#define CODEC_EXTENSION "codec"
#define CODEC_PREFIX ""
#endif

#ifdef HAVE_RECORDING
enum rec_format_indexes
{
    __REC_FORMAT_START_INDEX = -1,

    /* start formats */

    REC_FORMAT_PCM_WAV,
    REC_FORMAT_AIFF,
    REC_FORMAT_WAVPACK,
    REC_FORMAT_MPA_L3,

    /* add new formats at any index above this line to have a sensible order -
       specified array index inits are used
       REC_FORMAT_CFG_NUM_BITS should allocate enough bits to hold the range
       REC_FORMAT_CFG_VALUE_LIST should be in same order as indexes
    */

    REC_NUM_FORMATS,

    REC_FORMAT_DEFAULT = REC_FORMAT_PCM_WAV,
    REC_FORMAT_CFG_NUM_BITS = 2
};

#define REC_FORMAT_CFG_VAL_LIST "wave,aiff,wvpk,mpa3"

/* get REC_FORMAT_* corresponding AFMT_* */
extern const int rec_format_afmt[REC_NUM_FORMATS];
/* get AFMT_* corresponding REC_FORMAT_* */
/* unused: extern const int afmt_rec_format[AFMT_NUM_CODECS]; */

#define AFMT_ENTRY(label, root_fname, enc_root_fname, func, ext_list) \
    { label, root_fname, func, ext_list }
#define AFMT_ENTRY_ENC(label, root_fname, enc_root_fname, func, ext_list) enc_root_fname
const char *get_codec_enc_root_fn(int type);
#else /* !HAVE_RECORDING */
#define AFMT_ENTRY(label, root_fname, enc_root_fname, func, ext_list) \
    { label, root_fname, func, ext_list }
#endif /* HAVE_RECORDING */

/** Database of audio formats **/
/* record describing the audio format */
struct mp3entry;
struct afmt_entry
{
    const char *label;      /* format label */
    const char *codec_root_fn; /* root codec filename (sans _enc and .codec) */
    bool (*parse_func)(int fd, struct mp3entry *id3); /* return true on success */
    const char *ext_list;    /* NULL terminated extension
                               list for type with the first as
                               the default for recording */
};

/* database of labels and codecs. add formats per above enum */
extern const struct afmt_entry audio_formats[AFMT_NUM_CODECS];

#if MEMORYSIZE > 8
#define ID3V2_BUF_SIZE 1800
#define ID3V2_MAX_ITEM_SIZE 500
#elif MEMORYSIZE > 2
#define ID3V2_BUF_SIZE 900
#define ID3V2_MAX_ITEM_SIZE 240
#else
#define ID3V2_BUF_SIZE 300
#define ID3V2_MAX_ITEM_SIZE 90
#endif

enum {
    ID3_VER_1_0 = 1,
    ID3_VER_1_1,
    ID3_VER_2_2,
    ID3_VER_2_3,
    ID3_VER_2_4
};

#ifdef HAVE_ALBUMART

#define AA_FLAGS_SHIFT 4
#define AA_CLEAR_FLAGS_MASK ~(-1UL << AA_FLAGS_SHIFT)

enum mp3_aa_type {
    AA_TYPE_UNKNOWN,
    AA_TYPE_BMP,
    AA_TYPE_PNG,
    AA_TYPE_JPG,

    AA_FLAG_ID3_UNSYNC = 1 << (AA_FLAGS_SHIFT + 0),
    AA_FLAG_VORBIS_BASE64 = 1 << (AA_FLAGS_SHIFT + 1),
};

struct mp3_albumart {
    enum mp3_aa_type type;
    int size;
    off_t pos;
};
#endif

enum character_encoding {
    CHAR_ENC_ISO_8859_1 = 1,
    CHAR_ENC_UTF_8,
    CHAR_ENC_UTF_16_LE,
    CHAR_ENC_UTF_16_BE,
};

/* cache embedded cuesheet details */
struct embedded_cuesheet {
    int size;
    off_t pos;
    enum character_encoding encoding;
};

/* where the embedded lyrics text is (ID3 USLT, MP4 (c)lyr, a Vorbis
   comment, an APE item); it is only read when shown, by
   embedded_lyrics_read(). pos is a file offset; in an Ogg track (by its
   codectype) it is in a page of the comment packet and the size bytes go on
   past the headers of the pages after it, which they don't count */
struct embedded_lyrics {
    int size;
    off_t pos;
    enum character_encoding encoding;
};

/* where an ID3v2 tag's synced lyrics are (a SYLT frame, SLT in ID3v2.2):
   its body, from its text encoding on, read only when shown, by
   id3_read_synced_lyrics(). size 0 for none */
enum synced_lyrics_unsync {
    SYNCED_LYRICS_PLAIN = 0,
    SYNCED_LYRICS_UNSYNC_FRAME, /* ID3v2.4's: size is its bytes in the file */
    SYNCED_LYRICS_UNSYNC_TAG,   /* ID3v2.2/2.3's: size is its bytes undone */
};

struct embedded_synced_lyrics {
    int size;
    off_t pos;
    unsigned char unsync; /* enum synced_lyrics_unsync */
};

/* Chapters in the file itself: where the tag reader saw them. They are read
   as the track is buffered to play (apps/chapters.c), not for the database */
enum chapters_source {
    CHAPTERS_NONE = 0,
    CHAPTERS_ID3V23,    /* ID3v2.3 CHAP frames, from the first to the last */
    CHAPTERS_ID3V24,    /* and ID3v2.4's */
    CHAPTERS_MP4_CHPL,  /* a Nero chapter list, from its count on */
    CHAPTERS_MP4_TRACK, /* a QuickTime chapter track, its trak's contents */
};

struct embedded_chapters {
    int size;
    off_t pos;
    unsigned char source; /* enum chapters_source */
};

struct chapters;

struct mp3entry {
    char path[MAX_PATH];
    char* title;
    char* artist;
    char* album;
    char* genre_string;
    char* disc_string;
    char* track_string;
    char* year_string;
    char* composer;
    char* comment;
    char* albumartist;
    char* grouping;
    int discnum;
    int tracknum;
    int layer;
    int year;
    unsigned char id3version;
    /* the bits of a sample of a lossless file, as its header gives them (16
       for a CD's); 0 when not known: from the database, a lossy format, or
       not integer PCM */
    unsigned char bits_per_sample;
    unsigned int codectype;
    unsigned int bitrate;
    unsigned long frequency;
    unsigned long id3v2len;
    unsigned long id3v1len;
    unsigned long first_frame_offset; /* Byte offset to first real MP3 frame.
                                         Used for skipping leading garbage to
                                         avoid gaps between tracks. */
    unsigned long filesize; /* without headers; in bytes */
    unsigned long length;   /* song length in ms */
    unsigned long elapsed;  /* ms played */

    int lead_trim;          /* Number of samples to skip at the beginning */
    int tail_trim;          /* Number of samples to remove from the end */

    /* Added for Vorbis, used by mp4 parser as well. */
    uint64_t samples;  /* number of samples in track */

    /* MP3 stream specific info */
    unsigned long frame_count; /* number of frames in the file (if VBR) */

    /* Used for A52/AC3 */
    unsigned long bytesperframe; /* number of bytes per frame (if CBR) */

    /* Xing VBR fields */
    bool vbr;
    bool has_toc;           /* True if there is a VBR header in the file */
    unsigned char toc[100]; /* table of contents */

    /* Added for AAC HE SBR: the file counts the AAC core's samples, which
       SBR doubles; without CODEC_AAC_SBR_DEC, it counts at the SBR rate,
       twice the core's samples decoded */
    bool needs_upsampling_correction; /* flag used by aac codec */

    /* these following two fields are used for local buffering */
    char id3v2buf[ID3V2_BUF_SIZE];
    char id3v1buf[4][92];

    /* resume related */
    unsigned long offset;  /* bytes played */
    int index;             /* playlist index */
    bool skip_resume_adjustments;

#ifdef HAVE_TAGCACHE
    unsigned char autoresumable; /* caches result of autoresumable() */

    /* runtime database fields */
    long tagcache_idx;     /* 0=invalid, otherwise idx+1 */
    int rating;
    int score;
    long playcount;
    long lastplayed;
    long playtime;
#endif

    /* replaygain support */
    long track_level;   /* holds the level in dB * (1<<FP_BITS) */
    long album_level;
    long track_gain;    /* s19.12 signed fixed point. 0 for no gain. */
    long album_gain;
    long track_peak;    /* s19.12 signed fixed point. 0 for no peak. */
    long album_peak;

#ifdef HAVE_ALBUMART
    bool has_embedded_albumart;
    struct mp3_albumart albumart;
#endif

    /* Cuesheet support */
    bool has_embedded_cuesheet;
    struct embedded_cuesheet embedded_cuesheet;
    struct cuesheet *cuesheet;

    bool has_embedded_lyrics;
    struct embedded_lyrics embedded_lyrics;
    struct embedded_synced_lyrics synced_lyrics;
    /* The Comments Music shows, whole, where they are in the file, read
       when Album Notes shows them (embedded_comment_read()); size 0 for
       none. ID3's COMM without a description, as Music writes it, not
       iTunes' own (iTunNORM, iTunSMPB, iTunPGAP), whose descriptions name
       them; MP4's (c)cmt; the first COMMENT or DESCRIPTION of Vorbis
       comments, or an APE Comment item. pos, encoding and an Ogg track's
       pages as embedded_lyrics has them */
    struct embedded_lyrics embedded_comment;

    struct embedded_chapters embedded_chapters;
    /* of the track playing only: its chapters in the audio buffer's scratch */
    struct chapters *chapters;

    /* Musicbrainz Track ID */
    char* mb_track_id;

    /* For ASF files with MP3 audio stream */
    bool is_asf_stream;

    /* the format as far as the path tells, from the database until the file has
       been read: codectype being set is what says the file has */
    unsigned int path_codectype;

    /* The Sort fields, what Music sorts the names by: "Beatles, The" for
       "The Beatles". Read for the database only (METADATA_SORT_FIELDS), as
       they take room in id3v2buf that playback has for the other tags. */
    bool read_sort_fields;
    char *artist_sort;
    char *albumartist_sort;
    char *album_sort;
    char *title_sort;
    char *composer_sort;

    /* the file says it's part of a compilation, as iTunes marks one: TCMP
       or TCP (ID3v2), cpil (MP4), COMPILATION (Vorbis comments, APE) */
    bool compilation;

    /* Its content advisory, as iTunes marks it (ID3_ADVISORY_*): rtng
       (MP4), TXXX:ITUNESADVISORY (ID3v2), ITUNESADVISORY (Vorbis comments,
       APE) */
    unsigned char advisory;
    /* and the copyright of its release, "(P) 2009 Label": cprt (MP4), TCOP
       (ID3v2), COPYRIGHT (Vorbis comments, APE), the ASF header's. Read for
       the database only (METADATA_COPYRIGHT), as the Sort fields are */
    bool read_copyright;
    /* genre_string with every value of the file's genre, not the first:
       "Rock; Pop", ID3's numbers as the tag has them ("(17)", "17"), whole
       values within ID3V2_MAX_ITEM_SIZE in all. For apps/genres.c to split
       (METADATA_ALL_GENRES); the database and playback keep one value. Here,
       in the padding before copyright, so the struct's size is the same. */
    bool read_all_genres;
    char *copyright;
};

/* the values iTunes gives the advisory: 4 is its old "explicit" */
#define ID3_ADVISORY_NONE     0
#define ID3_ADVISORY_EXPLICIT 1
#define ID3_ADVISORY_CLEAN    2
static inline unsigned char id3_advisory_of(long value)
{
    return value == 1 || value == 4 ? ID3_ADVISORY_EXPLICIT
           : value == 2 ? ID3_ADVISORY_CLEAN : ID3_ADVISORY_NONE;
}

unsigned int probe_file_format(const char *filename); /* returns audio_fmt */
/* an MP4 file's sound was sold with a lock on it and can't be decoded here
 * (mp4.c) */
bool mp4_protected(int fd);
bool get_metadata(struct mp3entry* id3, int fd, const char* trackname);
bool get_metadata_ex(struct mp3entry* id3, int fd, const char* trackname, int flags);
bool get_metadata_afmt(struct mp3entry* id3, int fd, const char* trackname, int audio_fmt, int flags);
void adjust_mp3entry(struct mp3entry *entry, void *dest, const void *orig);
void copy_mp3entry(struct mp3entry *dest, const struct mp3entry *orig);
void wipe_mp3entry(struct mp3entry *id3);
ssize_t embedded_lyrics_read(int fd, const struct mp3entry *id3, void *buf,
                             size_t size);
/* and of its comment (embedded_comment), alike */
ssize_t embedded_comment_read(int fd, const struct mp3entry *id3, void *buf,
                              size_t size);

/* Called by the chapter readers with each chapter's start and its title as
 * UTF-8 */
typedef void chapter_add_fn(void *ctx, unsigned long ms, const char *title);

void id3_read_chapters(int fd, int size, bool v24, chapter_add_fn *add,
                       void *ctx);
/* The first bytes of the track's SYLT frame's body into buf, at most size,
 * unsynchronisation undone: what is read, which can be less than the
 * frame, or -1 */
int id3_read_synced_lyrics(int fd, const struct mp3entry *id3, void *buf,
                           int size);
void mp4_read_chapters(int fd, int size, bool nero, chapter_add_fn *add,
                       void *ctx);

void fill_metadata_from_path(struct mp3entry *id3, const char *trackname);
int get_audio_base_codec_type(int type);
const char * get_codec_string(int type);
bool rbcodec_format_is_atomic(int afmt);
bool format_buffers_with_offset(int afmt);

#endif
