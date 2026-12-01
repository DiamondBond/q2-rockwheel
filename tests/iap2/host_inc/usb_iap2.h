/* The host test's stand-in for firmware/export/usb_iap2.h: what artwork.c
 * takes of it, the cap as that has it */
#pragma once
#include <stdbool.h>
#define IAP2_COVER_FILE_MAX (512 * 1024)
bool iap2_cover_to_read(void);
void iap2_cover_read(void);
bool iap2_cover_waits(void);
