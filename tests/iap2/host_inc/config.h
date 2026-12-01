/* The host test's stand-in for the firmware's config.h: link.c and
 * control.c need nothing of it, artwork.c the covers and iAP */
#pragma once
/* artwork.c's: the iPod's covers, and its USB iAP for usb_iap2.h's */
#define HAVE_ALBUMART
#define USB_ENABLE_IAP
