/* The host test's stand-in for the firmware's config.h: link.c and
 * control.c need nothing of it, artwork.c the covers, iAP and the screen */
#pragma once
/* artwork.c's: the iPod's covers, and its USB iAP for usb_iap2.h's */
#define HAVE_ALBUMART
#define USB_ENABLE_IAP
/* and the screen's depth: the Video's and the classic's, RGB565
   (config/ipodvideo.h, ipod6g.h), whose pixels artwork.c codes; below 16,
   a greyscale screen's, the 4G's, which gives no car a cover, it takes
   each colour as 0 */
#define LCD_DEPTH 16
