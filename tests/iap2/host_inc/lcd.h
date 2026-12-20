/* The host test's stand-in for the firmware's lcd.h: RGB565 pixels and the
 * bitmap artwork.c reads */
#pragma once
#include <stdint.h>
#include "config.h"
#if LCD_DEPTH != 16
#error "the stand-in's pixels are RGB565: config.h's LCD_DEPTH 16"
#endif
typedef uint16_t fb_data;
struct bitmap
{
    int width, height;
    unsigned char *data;
};
#define RGB_UNPACK_RED(x)   ((((x) >> 11) & 0x1f) << 3)
#define RGB_UNPACK_GREEN(x) ((((x) >> 5) & 0x3f) << 2)
#define RGB_UNPACK_BLUE(x)  (((x) & 0x1f) << 3)
