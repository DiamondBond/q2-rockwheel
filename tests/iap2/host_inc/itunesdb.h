/* The host test's stand-in for apps/itunesdb.h: ArtworkDB's covers */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define ITUNESDB_HAVE_ART
struct mp3entry;
struct bitmap;
struct itunesdb_art {
    char path[64];
    uint32_t offset;
    int width, height;
    int slide;
    uint32_t colour;
    int reason;
};
struct itunesdb_large_art {
    char path[64];
    uint32_t offset;
    int pitch, x, y, width, height;
    bool turned;
};
bool itunesdb_find_track_art(const struct mp3entry *id3, const char *path,
                             struct itunesdb_art *art);
bool itunesdb_find_large_of(const char *path, const struct itunesdb_art *art,
                            struct itunesdb_large_art *large);
int itunesdb_load_large_art_rows(const struct itunesdb_large_art *art,
                                 int y, int rows, void *pixels);
int itunesdb_load_art_rows(const struct itunesdb_art *art, int y, int rows,
                           void *pixels);
