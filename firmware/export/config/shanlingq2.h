/*
 * This config file is for the Shanling Q2 (hosted on the stock Linux)
 */

/* For Rolo and boot loader */
#define MODEL_NUMBER 134

#define MODEL_NAME   "Shanling Q2"

/* LCD dimensions: the 320x375 panel, used landscape, all of it (lcd-q2.c);
 * Classic has skins of its own for it (themes/iClassic-Square/375x320) */
#define LCD_WIDTH  375
#define LCD_HEIGHT 320
/* sqrt(375^2 + 320^2) / 3.5 = 141 */
#define LCD_DPI 141

#ifndef SIMULATOR
#define CONFIG_PLATFORM (PLATFORM_HOSTED)
#define PIVOT_ROOT "/mnt/mmc"
#endif

#define HAVE_FPU

#define HW_SAMPR_CAPS (SAMPR_CAP_44 | SAMPR_CAP_48 | SAMPR_CAP_88 | SAMPR_CAP_96 | SAMPR_CAP_176 | SAMPR_CAP_192)

/* define this if you have a colour LCD */
#define HAVE_LCD_COLOR

/* define this if you want album art for this target */
#define HAVE_ALBUMART

/* define this to enable bitmap scaling */
#define HAVE_BMP_SCALING

/* define this to enable JPEG decoding */
#define HAVE_JPEG

/* define this if you have access to the quickscreen */
#define HAVE_QUICKSCREEN

#define HAVE_HEADPHONE_DETECTION

/* The wheel's dark-screen gesture adjusts the volume through the portable
 * multimedia volume buttons (apps/misc.c's default_event_handler) */
#define HAVE_MULTIMEDIA_KEYS

/* define this if you would like tagcache to build on this target */
#define HAVE_TAGCACHE
/* the database in RAM, as on the iPod (config.h leaves it out of hosted
 * builds): RockWheel's lists and Cover Flow are made from it */
#define HAVE_TC_RAMCACHE

/* the iPod Video's pixels, which RockWheel's drawing takes fb_data for;
 * lcd-q2.c widens them to the panel's 32 bpp */
#define LCD_DEPTH  16
#define LCD_PIXELFORMAT RGB565

#define CONFIG_LCD LCD_INGENIC_LINUX

/* Define this if the LCD can be toggled */
#define HAVE_LCD_ENABLE

#define HAVE_BACKLIGHT
#define HAVE_BACKLIGHT_BRIGHTNESS
/* the key that wakes the screen (often the wheel's centre) only wakes it */
#define DEFAULT_BL_FILTER_FIRST_KEYPRESS true
/* 1..20 is stock's brightness 5..100 (backlight-q2.c); 10 is stock's default */
#define MIN_BRIGHTNESS_SETTING     1
#define MAX_BRIGHTNESS_SETTING     20
#define DEFAULT_BRIGHTNESS_SETTING 10

/* define this if you have a real-time clock */
#define CONFIG_RTC RTC_HOSTED

/* The number of bytes reserved for loadable codecs */
#define CODEC_SIZE 0x100000

/* The number of bytes reserved for loadable plugins */
#define PLUGIN_BUFFER_SIZE 0x200000

/* KeyPad configuration for plugins: the iPod's buttons and wheel */
#define CONFIG_KEYPAD IPOD_4G_PAD
#define HAVE_SCROLLWHEEL
/* wheel_policy.c's (RockWheel's lists take their rows from it), as the iPod
 * Video's; the Q2's wheel posts no speed, so a step is a row */
#define WHEEL_ACCEL_START 360
#define WHEEL_ACCELERATION 3

/* Linux handles USB; Rockbox leaves it alone */
#ifndef SIMULATOR
#define USB_NONE
#endif

#define CONFIG_BATTERY_MEASURE PERCENTAGE_MEASURE

/* Linux controls charging, we can monitor */
#define CONFIG_CHARGING CHARGING_MONITOR

/* Define this if you have a software controlled poweroff */
#define HAVE_SW_POWEROFF

/* "power off" returns to the stock player, so it is fine while charging */
#define HAVE_POWEROFF_WHILE_CHARGING

/* Define this to the CPU frequency */
#define CPU_FREQ            1200000000

/* The microSD card is the only storage */
#define CONFIG_STORAGE STORAGE_HOSTFS
#define HAVE_STORAGE_FLUSH

/* Audio codec */
#define HAVE_SHANLINGQ2_CODEC
#define HAVE_ALSA_32BIT
/* low gain unless asked: safer for sensitive earphones */
#define TARGET_DEFAULT_DAC_POWER_MODE SOUND_LOW_POWER
/* stock's "Low Delay Slow" filter, Rockbox's "Short Slow" */
#define TARGET_DEFAULT_FILTER_ROLL_OFF 3

/* We don't have hardware controls */
#define HAVE_SW_TONE_CONTROLS

/* Battery: the 1850 mAh cell of Shanling's specification (q2-pod's
 * docs/hardware.md), not the AXP2101 driver's energy_full_design (4000) */
#define BATTERY_CAPACITY_DEFAULT 1850 /* default battery capacity */
#define BATTERY_CAPACITY_MIN 1850  /* min. capacity selectable */
#define BATTERY_CAPACITY_MAX 1850 /* max. capacity selectable */
#define BATTERY_CAPACITY_INC 0   /* capacity increment */

/* ROLO */
#define BOOTFILE_EXT "q2"
#define BOOTFILE     "rockbox." BOOTFILE_EXT
#define BOOTDIR      ROCKBOX_DIR
