/* The host test's stand-in for metadata.h: what artwork.c reads of a
 * track's tags */
#pragma once
#include <stdbool.h>
#include <sys/types.h>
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
struct mp3entry {
    char path[260];
    bool has_embedded_albumart;
    struct mp3_albumart albumart;
};
