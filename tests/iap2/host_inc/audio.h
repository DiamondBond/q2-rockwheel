/* The host test's stand-in for the firmware's audio.h */
#pragma once
#include <stdbool.h>
struct mp3entry;
struct mp3entry *audio_current_track(void);
bool audio_peek_track(struct mp3entry *id3, int offset);
