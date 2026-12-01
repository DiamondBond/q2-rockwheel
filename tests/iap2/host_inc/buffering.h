/* The host test's stand-in for apps/buffering.h: the handles artwork.c
 * holds a cover in */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
enum data_type { TYPE_UNKNOWN = 0, TYPE_CUESHEET = 5 };
int bufalloc(const void *src, size_t size, enum data_type type);
ssize_t bufgetdata(int handle_id, size_t size, void **data);
bool bufclose(int handle_id);
bool buf_pin_handle(int handle_id, bool pin);
