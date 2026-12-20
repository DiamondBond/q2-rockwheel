/*
 * This config file is for iPod 6G / Classic
 */

#define IPOD_ARCH 1

/* For Rolo and boot loader */
#define MODEL_NUMBER 71

#define MODEL_NAME   "Apple iPod Classic/6G"

/* define this if you use an ATA controller */
#define CONFIG_STORAGE STORAGE_ATA

#define STORAGE_NEEDS_BOUNCE_BUFFER

#define HAVE_ATA_DMA
#define ATA_MAX_UDMA 4
#define ATA_MAX_MWDMA 2

/* define this if the ATA controller and method of USB access support LBA48 */
#define HAVE_LBA48

/* define this if you have recording possibility */
#define HAVE_RECORDING
//#define HAVE_AGC
//#define HAVE_HISTOGRAM

/* Define bitmask of input sources - recordable bitmask can be defined
   explicitly if different */
#define INPUT_SRC_CAPS (SRC_CAP_MIC | SRC_CAP_LINEIN)

/* define the bitmask of hardware sample rates */
#define HW_SAMPR_CAPS   (SAMPR_CAP_44 | SAMPR_CAP_22 | SAMPR_CAP_11 \
                       | SAMPR_CAP_48 | SAMPR_CAP_24 | SAMPR_CAP_12 \
                       | SAMPR_CAP_32 | SAMPR_CAP_16 | SAMPR_CAP_8)

/* define the bitmask of recording sample rates */
#define REC_SAMPR_CAPS  (SAMPR_CAP_44 | SAMPR_CAP_22 | SAMPR_CAP_11 \
                       | SAMPR_CAP_48 | SAMPR_CAP_24 | SAMPR_CAP_12 \
                       | SAMPR_CAP_32 | SAMPR_CAP_16 | SAMPR_CAP_8)




/* define this if you can flip your LCD */
//#define HAVE_LCD_FLIP

/* define this if you have a colour LCD */
#define HAVE_LCD_COLOR

/* define this if you want album art for this target */
#define HAVE_ALBUMART

/* define this to enable bitmap scaling */
#define HAVE_BMP_SCALING

/* define this to enable JPEG decoding */
#define HAVE_JPEG

/* S5L8702 VPU-B hardware H.264 decoder. */
#ifndef SIMULATOR
#define HAVE_HW_H264
#endif

/* define this if you can invert the colours on your LCD */
//#define HAVE_LCD_INVERT

/* define this if you have access to the quickscreen */
#define HAVE_QUICKSCREEN

/* define this if you would like tagcache to build on this target */
#define HAVE_TAGCACHE

/* define this if the unit uses a scrollwheel for navigation */
#define HAVE_SCROLLWHEEL
#define HAVE_WHEEL_ACCELERATION
/* from a turn a second, as on the iPod Video and photo */
#define WHEEL_ACCEL_START 360
#define WHEEL_ACCELERATION 3

/* Define this if you can detect headphones */
#define HAVE_HEADPHONE_DETECTION

/* LCD dimensions */
#define LCD_WIDTH  320
#define LCD_HEIGHT 240
/* sqrt(320^2 + 240^2) / 2.5 = 160.0 */
#define LCD_DPI 160
#define LCD_DEPTH  16   /* pseudo 262.144 colors */
#define LCD_PIXELFORMAT RGB565 /* rgb565 */

#ifndef BOOTLOADER
/* Night Shift, Display's and Night Mode's: the pixels warmed on their way to
   the display (lcd_set_tint()), in the copy each update makes for its DMA */
#define HAVE_LCD_TINT
#ifndef SIMULATOR
/* An update returns while its DMA still sends the copy, and the next one
   waits for that DMA before copying: a thread that composes frames waits
   first (lcd_update_wait()), for a scrolling line's step not to go out in
   them */
#define HAVE_LCD_UPDATE_WAIT
/* Boosted, an update's DMA starts behind the panel's scan, timed from the
   rise of its TE line, as Apple's firmware times its frames: no scan shows
   two frames (lcd-s5l8702.c) */
#define HAVE_LCD_TE_SYNC
#endif
#endif

/* Define this if the LCD can shut down */
#define HAVE_LCD_SHUTDOWN

/* Define this if your LCD can be enabled/disabled */
#define HAVE_LCD_ENABLE

/* Define this if the target supports composite video output. */
#ifndef SIMULATOR
#define HAVE_COMPOSITE_VIDEO_OUT
#endif

/* Define this if your LCD can be put to sleep. HAVE_LCD_ENABLE
   should be defined as well. */
#ifndef BOOTLOADER
#define HAVE_LCD_SLEEP
#define HAVE_LCD_SLEEP_SETTING
/* The target tells whether its light is on, its PMU's fade out included
   (backlight_hw_lit(), backlight-6g.c): the LCD never sleeps under it, which
   would show white, Keep Picture Off included; in the iPod's sleep it sleeps
   whatever Keep Picture says, as the iPod Video's does, once the light is
   out (backlight.c) */
#define HAVE_BACKLIGHT_HW_LIT
#endif

#define CONFIG_KEYPAD IPOD_4G_PAD

/* Define this to have CPU boosted while scrolling in the UI */
#define HAVE_GUI_BOOST

#define AB_REPEAT_ENABLE
#define ACTION_WPSAB_SINGLE ACTION_WPS_BROWSE

/* define this if you have a disk storage, i.e. something
   that needs spinups and can cause skips when shaked */
#define HAVE_DISK_STORAGE

/* Define this to enable morse code input */
#define HAVE_MORSE_INPUT




/* define this if you have a real-time clock */
#define CONFIG_RTC RTC_NANO2G

/* Define if the device can wake from an RTC alarm */
//#define HAVE_RTC_ALARM

#define CONFIG_LCD LCD_IPOD6GNANO3G4G

/* Define the type of audio codec */
#define HAVE_CS42L55

#define HAVE_PCM_DMA_ADDRESS

/* Define this for LCD backlight available */
#define HAVE_BACKLIGHT
#define HAVE_BACKLIGHT_BRIGHTNESS

/* Define this if you have a software controlled poweroff */
#define HAVE_SW_POWEROFF

#ifndef BOOTLOADER
/* Idle, a held Play and the Sleep Timer put the iPod to sleep, dark with all
   kept in memory, as on the iPod Video, not Apple's hibernation; it powers
   off after the hours Turn Off After Sleep sets, or sooner on a low battery
   (powermgmt.c). Asleep it keeps the unboosted 54 MHz, the lowest of the
   clocks system-s5l8702.c sets up, and the CS42L55 stays on: there's no
   standby for it (HAVE_DAC_STANDBY); but at 32 kHz, below */
#define HAVE_IDLE_SLEEP
#ifndef SIMULATOR
/* Asleep with all done, the S5L8702 stops on the PMU's 32 kHz clock with
   SDRAM in self-refresh, as Apple's light sleep, until a press, Hold, the
   headphones, the inline remote, USB, a charger, an accessory or the PMU's
   alarm wakes it (sleep32.h) */
#define HAVE_SLEEP_32KHZ
#endif
/* each sleep's battery in health.log, at its start, each hour of it on
   battery and at its end, its time at 32 kHz and what woke it there, kept
   in memory until USB or a power-off writes it: what a sleep takes, as
   measured (powermgmt.c, health_log.c) */
#define HAVE_SLEEP_LOG
#endif

/* Buffer for plugins and codecs. */
#define PLUGIN_BUFFER_SIZE  0x200000 /* 2 MiB */
#define CODEC_SIZE          0x80000 /* 512 KiB */

/* 6g has a standard battery of 550mAh, except for the thick 6g (2007 160gb)
 * which has a standard battery of 850mAh.
 *
 * It's possible to buy 3rd party batteries up to 3000mAh.
 */
#define BATTERY_CAPACITY_DEFAULT 550 /* only for variable initialisation */
/* Battery Capacity's default by the model in SysCfg, as the iPod Video's
   goes by its RAM (battery_default_capacity(), powermgmt-6g.c) */
#define BATTERY_CAPACITY_DEFAULT_THIN  550
#define BATTERY_CAPACITY_DEFAULT_THICK 850 /* the 160 GB of 2007 */
/* Battery Capacity's range, as the iPod Video's and the photo's
   (ipodvideo.h) */
#define BATTERY_CAPACITY_MIN     300 /* min. capacity selectable */
#define BATTERY_CAPACITY_MAX     5000 /* max. capacity selectable */
#define BATTERY_CAPACITY_INC      50 /* capacity increment */


#define CONFIG_BATTERY_MEASURE VOLTAGE_MEASURE

/* Hardware controlled charging with monitoring */
#define CONFIG_CHARGING CHARGING_MONITOR

/* define current usage levels */
#define CURRENT_NORMAL     18  /* playback @48MHz clock, backlight off */
#define CURRENT_BACKLIGHT  23  /* maximum brightness */
#define CURRENT_RECORD      2  /* FIXME: placeholder value */
/* The most the iPod draws from its battery, lit, playing at 216 MHz with
   the hard disk seeking. PROVISIONAL, from no measurement or sheet of the
   classic's: the disk about 400 (a 1.8" drive of the Video's Toshiba family,
   1.1 to 1.3 W at 3.3 V), the rest about 100 (CURRENT_NORMAL's 18, the light's
   23, the boost). A flash card draws far less, so the limit only allows a
   faster fall than it needs. The level shown on battery falls no faster than
   this would take a percent (powermgmt.c). */
#define CURRENT_MAX_DRAW  500
/* The battery's current as the level shown models it, the classic measuring
   none, in mA: asleep, awake dark (playing), lit, and added at 216 MHz.
   About 0.85 of the currents estimated: 15 asleep, from a night's sleep
   log (12 to 18), 20 dark (CURRENT_NORMAL's 18), 45 lit (the light's 23
   besides) and the boost's 45. With Battery Capacity set to the battery's,
   a part of the load's sag is left in rather than a level read high; left
   at the default under a large replacement, the resistance taken from it
   is 1.5 to 2 times the battery's, and the level reads up to about 5 to 7 %
   high in use (powermgmt.c, level_current(), level_r_mohm()). PROVISIONAL,
   as the estimates are */
#define LEVEL_COMP_SLEEP_MA 13
#define LEVEL_COMP_DARK_MA  17
#define LEVEL_COMP_LIT_MA   38
#define LEVEL_COMP_BOOST_MA 38

/* define this if the unit can be powered or charged via USB */
#define HAVE_USB_POWER

/* Define this if your LCD can set contrast */
//#define HAVE_LCD_CONTRAST

/* Define Apple remote tuner */
//#define CONFIG_TUNER IPOD_REMOTE_TUNER
//#define HAVE_RDS_CAP
//#define CONFIG_RDS RDS_CFG_PUSH

/* The exact type of CPU */
#define CONFIG_CPU S5L8702

/* I2C interface */
#define CONFIG_I2C I2C_S5L8702

#define HAVE_USB_CHARGING_ENABLE

/* The size of the flash ROM */
#define FLASH_SIZE 0x100000

/* Define this to the CPU frequency */
#define CPU_FREQ        216000000

/* define this if the hardware can be powered off while charging */
#define HAVE_POWEROFF_WHILE_CHARGING

/* Define this if you can read an absolute wheel position */
#define HAVE_WHEEL_POSITION

#define HAVE_ATA_SMART

/* define this if the device has larger sectors when accessed via USB */
#define MAX_VIRT_SECTOR_SIZE 4096

/* If we have no valid paritions, advertise this as our sector size */
#define DEFAULT_VIRT_SECTOR_SIZE 4096

/* This is the minimum access size for the device, even if it's larger than the logical sector size */
#define MAX_PHYS_SECTOR_SIZE 4096

/* define this if we want to support 512n and 4Kn drives */
#define MAX_VARIABLE_LOG_SECTOR 4096

#define HAVE_HARDWARE_CLICK

#ifndef BOOTLOADER
/* Settings > Clicker > Hold Clicks: two pulses of the clicker as Hold is
   switched (backlight.c, piezo_pulse()) */
#define HAVE_HOLD_CLICKS
#endif

/* Define this if you have adjustable CPU frequency */
#define HAVE_ADJUSTABLE_CPU_FREQ

#define BOOTFILE_EXT "ipod"
#define BOOTFILE "rockbox." BOOTFILE_EXT

/* Define this for FM radio input available */
#define HAVE_FMRADIO_IN

/** Port-specific settings **/

#if 0
/* Main LCD contrast range and defaults */
#define MIN_CONTRAST_SETTING        1
#define MAX_CONTRAST_SETTING        30
#define DEFAULT_CONTRAST_SETTING    19 /* Match boot contrast */
#endif

/* Main LCD backlight brightness range and defaults */
#define MIN_BRIGHTNESS_SETTING      1
#define MAX_BRIGHTNESS_SETTING      0x3f
#define DEFAULT_BRIGHTNESS_SETTING  0x20

/* USB defines */
#define CONFIG_USBOTG USBOTG_DESIGNWARE
#define USB_DW_CLOCK 0
#define USB_DW_TURNAROUND 5
/* logf() over USB serial (http://www.rockbox.org/wiki/PortalPlayerUsb) */
//#define USB_ENABLE_SERIAL
#define HAVE_USBSTACK
#define HAVE_USB_HID_MOUSE
#define USB_VENDOR_ID 0x05AC
#define USB_PRODUCT_ID 0x1261
#define USB_DEVBSS_ATTR __attribute__((aligned(32)))
#define HAVE_BOOTLOADER_USB_MODE
#ifdef BOOTLOADER
#define USBPOWER_BTN_IGNORE (~0)
#endif

#define USB_READ_BUFFER_SIZE (1024*24)

/* Rockbox's own USB mode answers as Apple's firmware does, with its names,
   the FireWire GUID from this iPod's SysCfg as the serial number and a
   description of an iPod classic, so that Finder sees an iPod classic and
   syncs it. There is no Apple's disk mode to restart into: an iPod whose
   SysCfg gives no GUID is shown to a computer as a plain drive instead
   (usb_fallback.h). Not in the bootloader's USB mode, which has neither
   the GUID nor the description to go with Apple's names */
#ifndef BOOTLOADER
#define USB_IPOD_IDENTITY
#endif

/* Serial */
#ifdef BOOTLOADER
#if 0 /* Enable/disable LOGF_SERIAL for bootloader */
#define HAVE_SERIAL
#define ROCKBOX_HAS_LOGF
#define LOGF_SERIAL
#endif
#else /* !BOOTLOADER */
#define HAVE_SERIAL
/* Disable iAP when LOGF_SERIAL is enabled to avoid conflicts */
#ifndef LOGF_SERIAL
#define IPOD_ACCESSORY_PROTOCOL
#endif
/* Inline earphone remote, decoded by the jack "Mikey" controller */
#define HAVE_MIKEY_REMOTE
#endif

/* Define this if you can switch on/off the accessory power supply */
#define HAVE_ACCESSORY_SUPPLY

/* Define this, if you can switch on/off the lineout */
#define HAVE_LINEOUT_POWEROFF

/* Define this if a programmable hotkey is mapped */
#define HAVE_HOTKEY

/* start with a logo on black, the way the stock firmware starts, instead
   of the Rockbox logo: the iPod Video's, in the middle of the screen as
   there, until this iPod's own boot screen gives its size and place */
#define STOCK_BOOT_LOGO
#define STOCK_BOOT_LOGO_Y 81

#ifdef BOOTLOADER
/* Keep the bootloader small: it runs from IRAM, where one of 113,984 B left
   under 5 KB free, and the installer needs unused NOR for it. So an
   exception shows its address and a panic its message, neither the call
   chain, and the bootloader draws only the mono system font and pictures
   without an alpha channel */
#define DISABLE_BACKTRACE
#define DISABLE_ALPHA_BITMAP
#endif

#ifndef BOOTLOADER
/* Six thread slots more than the 17. Made at boot: the main, backlight,
   storage, USB, scroll, power, database, audio, buffering, codec, playlist,
   serial iAP, PMU and Mikey threads, 14, and the dircache's while it builds.
   On demand: the album cover reader, Cover Flow's, a voice file's, the iAP
   worker once a car or dock over USB was used, a plugin left running: about
   20 at most. A thread that can't be made costs playback, Cover Flow or the
   cover's reader */
#define TARGET_EXTRA_THREADS 6
#endif
