/* The host test's stand-in for the firmware's system.h */
#pragma once
#include <stddef.h>
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define ARRAYLEN(a) (sizeof(a) / sizeof((a)[0]))
#include <stdint.h>
#define ALIGN_UP(n, a)   (((n) + (a) - 1) / (a) * (a))
#define ALIGN_DOWN(n, a) ((n) / (a) * (a))
