/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
 *
 * Copyright (C) 2002 by Heikki Hannikainen, Uwe Freese
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/
#ifndef _POWERMGMT_H_
#define _POWERMGMT_H_

#include <stdbool.h>
#include "config.h"

#define POWER_HISTORY_LEN 2*60   /* 2 hours of samples, one per minute */

enum charge_state_type
{
    /* sorted by increasing charging current (do not change!) */
#if CONFIG_CHARGING >= CHARGING_MONITOR
    CHARGE_STATE_DISABLED = -2, /* Disable charger use (safety measure) */
    CHARGE_STATE_ERROR = -1,    /* Some error occurred that should not allow
                                   turning on the charger again by software
                                   without user intervention (ie. replug) */
#endif
    DISCHARGING = 0,
#if CONFIG_CHARGING >= CHARGING_MONITOR
    TRICKLE,         /* For NiCd, battery maintenence phase */
                     /* For LiIon, low-current precharge phase */
    TOPOFF,          /* For NiCd, waiting for dead zone */
                     /* For LiIon, constant voltage phase */
    CHARGING,        /* For NiCd, main charge phase */
                     /* For LiIon, constant current phase */
#endif
};

/* tells what the charger is doing */
extern enum charge_state_type charge_state;

#if CONFIG_CHARGING
/*
 * Flag that the charger has been plugged in/removed: this is set for exactly
 * one time through the power loop when the charger has been plugged in.
 */
enum charger_input_state_type
{
    NO_CHARGER = 0,     /* No charger is present */
    CHARGER_UNPLUGGED,  /* Transitional state during CHARGER=>NO_CHARGER */
    CHARGER_PLUGGED,    /* Transitional state during NO_CHARGER=>CHARGER */
    CHARGER             /* Charger is present */
};

/* tells the state of the charge input */
extern enum charger_input_state_type charger_input_state;

/* Power input status saved on the power thread each loop */
extern unsigned int power_thread_inputs;

#endif /* CONFIG_CHARGING */

enum shutdown_type
{
    SHUTDOWN_POWER_OFF,
    SHUTDOWN_REBOOT,
};

#if CONFIG_CHARGING == CHARGING_TARGET
/* Include target-specific definitions */
#include "powermgmt-target.h"
#endif

/* Start up power management thread */
void powermgmt_init(void) INIT_ATTR;
/* load user battery levels */
#define BATTERY_LEVELS_USER    ROCKBOX_DIR"/battery_levels.cfg"
void init_battery_tables(void) INIT_ATTR;

#if CONFIG_CHARGING && !defined(CURRENT_MAX_CHG)
#define CURRENT_MAX_CHG   350  /* maximum charging current */
#endif

#ifndef BATT_AVE_SAMPLES
/* slw filter constant unless otherwise specified */
#define BATT_AVE_SAMPLES 128
#endif

#ifndef BATT_CURRENT_AVE_SAMPLES
/* semi arbitrary but needs to be 'large' for the time estimation algorithm */
#define BATT_CURRENT_AVE_SAMPLES 128
#endif

#ifndef POWER_THREAD_STEP_TICKS
/* 2HZ sample rate unless otherwise specified */
#define POWER_THREAD_STEP_TICKS (HZ/2)
#endif

struct battery_tables_t {
    unsigned short * const history;
    unsigned short * const disksafe;
    unsigned short * const shutoff;
    unsigned short * const discharge;
#if CONFIG_CHARGING
    unsigned short * const charge;
#endif
    const unsigned short elems;
    bool isdefault;
};

/* Returns battery status, filtered for runtime estimation */
int battery_level(void); /* percent */
int battery_time(void); /* minutes */
int battery_voltage(void); /* filtered batt. voltage in millivolts */
/* the target's last reading the filter took in, millivolts; -1 without one */
int battery_voltage_read(void);
int battery_current(void); /* battery current in milliamps
                            * (may just be a rough estimate) */

/* Implemented by the target, unfiltered */
int _battery_level(void); /* percent */
int _battery_time(void); /* minutes */
int _battery_voltage(void); /* voltage in millivolts */
int _battery_current(void); /* (dis)charge current in milliamps */

#if CONFIG_CHARGING >= CHARGING_TARGET
void powermgmt_init_target(void);
void charging_algorithm_close(void);
void charging_algorithm_step(void);
#endif

#ifdef HAVE_BATTERY_SWITCH
unsigned int input_millivolts(void); /* voltage that device is running from */
#endif /* HAVE_BATTERY_SWITCH */

#if defined(HAVE_BATTERY_SWITCH) || defined(HAVE_RESET_BATTERY_FILTER)
/* Set the filtered battery voltage (to adjust it before beginning a charge
 * cycle for instance where old, loaded readings will likely be invalid).
 * Also readjust when battery switch is opened or closed.
 */
void reset_battery_filter(int millivolts);
#endif /* HAVE_BATTERY_SWITCH || HAVE_RESET_BATTERY_FILTER */

/* Define this if the level shown holds still on battery (powermgmt.c): it
 * never rises there, and falls no faster than CURRENT_MAX_DRAW, the target's
 * largest draw in mA, would take a percent of Battery Capacity */
#if defined(CURRENT_MAX_DRAW) && !defined(BOOTLOADER) && \
    CONFIG_CHARGING >= CHARGING_MONITOR && \
    (CONFIG_BATTERY_MEASURE == VOLTAGE_MEASURE)
#define HAVE_BATTERY_LEVEL_HOLD
#endif

#ifdef HAVE_BATTERY_LEVEL_HOLD
/* .resume.cfg's "battery shown": the level shown when a power-off or a
   restart was asked for, which the shutdown's status save writes, or before
   a ROLO its caller's (battery_level_keep()); plus BATTERY_LEVEL_KEPT_INPUT
   after a power-off on a power input (HAVE_POWEROFF_WHILE_CHARGING), which
   the charge while off may have passed; -1 for none, as at every other
   save */
extern int battery_level_kept;
#define BATTERY_LEVEL_KEPT_INPUT 1000
/* At boot, .resume.cfg read: the level kept is shown again at once, unless
   the last session ended in a crash (crashed); once the filter has settled,
   the measurement's instead if it is more than 20 % off. One kept at a
   power-off on a power input counts only for a boot on one with the charger
   charging (charging_state()). battery_level_kept is -1 after. */
void battery_level_restore(bool crashed);
/* The level shown, kept for the next boot (battery_level_kept): by the
   shutdown, which on a power input marks it at a classic's power-off, keeps
   it plain at a classic's restart and drops it on the other models
   (sys_poweroff(), sys_reboot()); by a ROLO's caller, as the boot follows at
   once, on a power input too, which writes it with the status and sets
   battery_level_kept to -1 again if the restart fails. */
void battery_level_keep(void);
/* For health.log: what battery_level_restore() did with the level kept */
enum battery_boot_use
{
    BATTERY_BOOT_UNREAD,       /* not run yet */
    BATTERY_BOOT_NONE,         /* none kept */
    BATTERY_BOOT_SHOWN,        /* shown at once */
    BATTERY_BOOT_CRASHED,      /* not: the last session ended in a crash */
    BATTERY_BOOT_LATE,         /* not: the hold had begun */
    BATTERY_BOOT_ON_BATTERY,   /* not: kept on an input, the boot on battery */
    BATTERY_BOOT_NOT_CHARGING, /* not: kept on an input, the charger not
                                  charging */
};
/* ...as it ran, the level (-1 for none), whether kept at a power-off on a
   power input, and the inputs (power_input_status()'s bits, as the power
   thread last read them) and charging_state() then */
struct battery_boot
{
    long tick;
    int level;
    bool input;
    enum battery_boot_use use;
    unsigned int inputs;
    bool charging;
};
const struct battery_boot *battery_level_boot(void);
/* For health.log: the level the one shown follows on battery, of the
   filter compensated for the load (powermgmt.c's level_table); the target's
   tables' of the plain filter, as before; the compensation between the two
   filters, mV, and the resistance it takes, mOhm. False if
   battery_levels.cfg's tables are in use, which are read as before, not
   compensated */
bool battery_level_comp(int *level, int *stock, int *comp_mv, int *r_mohm);
#endif

/* read unfiltered battery info */
void battery_read_info(int *voltage, int *level);

/* Tells if the battery level is safe for disk writes */
bool battery_level_safe(void);

void set_poweroff_timeout(int timeout);
#if BATTERY_CAPACITY_INC > 0
void set_battery_capacity(int capacity); /* set local battery capacity value */
#endif
int get_battery_capacity(void); /* get local battery capacity value */

void set_sleeptimer_duration(int minutes);
bool get_sleep_timer_active(void);
int get_sleep_timer(void);
void set_keypress_restarts_sleep_timer(bool enable);
void handle_auto_poweroff(void);
void set_car_adapter_mode(bool setting);
void reset_poweroff_timer(void);
#ifdef HAVE_IDLE_SLEEP
/* a held Play: the sleep, the music paused; from the button tick too */
void sys_sleep(void);
/* a Play held on past that sleep: the power-off from it, all saved; from the
   button tick. Not on a power input, where it stays asleep */
void sys_sleep_poweroff(void);
/* Turn Off After Sleep: the hours of sleep on battery before the power-off;
   -1 for Never. Below 20 % it powers off after 10 minutes of sleep whatever
   this is. */
void set_sleep_poweroff(int hours);
/* Whether a press ending now may have begun in the sleep and woken the iPod:
   asleep still, or awake again for less than a second, which a press that isn't
   held (REPEAT_START) and the step that wakes it (POWER_THREAD_STEP_TICKS) fit
   in. A menu's Sleep or Turn Off then doesn't act on the Select that woke it. */
bool powermgmt_waking(void);
/* whether the iPod is in the sleep now */
bool powermgmt_asleep(void);
/* the sleep by idle and the power-off after it on or off, and 24 MHz while
   asleep (SLEEP_LOWER_CLOCK_DEFAULT) */
void powermgmt_set_sleep_options(bool auto_sleep, bool lower_clock);
/* from the power thread: into the sleep or out of it */
void powermgmt_sleep_now(bool on);
#ifdef HAVE_SLEEP_32KHZ
/* SYS_SLEEP_FLUSH's flush done, its event's data given back (misc.c): the
   sleep at 32 kHz waits for it */
void powermgmt_sleep_flushed(long flush);
#endif
#endif
#ifdef HAVE_SLEEP_LOG
/* A sleep's battery, for health.log's lines, what a sleep takes as
   measured: at its start, each hour of it on battery, at its end. Numbers
   only, kept by the power thread. */
#define SLEEP_LOG_HOURS 24
#define SLEEP_LOG_KEPT  2   /* ended sleeps not yet written */
enum
{
    SLEEP_BY_OTHER = 0,
    SLEEP_BY_IDLE,
    SLEEP_BY_PLAY,          /* sys_sleep(): a held Play, the main menu's
                               Sleep, or Turn Off on a power input */
    SLEEP_BY_TIMER,         /* the Sleep Timer */
};
enum
{
    SLEEP_END_USE = 0,      /* woken: a use, music, a power input */
    SLEEP_END_ASLEEP,       /* going on: USB connected meanwhile */
    SLEEP_END_OFF,          /* going on, a power-off on its way: */
    SLEEP_END_OFF_HOURS,    /* ...Turn Off After Sleep's hours */
    SLEEP_END_OFF_LOW,      /* ...a low battery's 10 minutes */
    SLEEP_END_OFF_HELD,     /* ...a Play held on */
};
struct sleep_log_battery
{
    short mv;               /* the filter's voltage */
    signed char shown;      /* the level shown, % */
    signed char measured;   /* the voltage's level, %; -1 unknown */
};
struct sleep_log
{
    long begun, ended;      /* current_tick; ended: the copy's, going on */
    unsigned char cause;    /* SLEEP_BY_ */
    unsigned char end;      /* SLEEP_END_ */
    unsigned char off_why;  /* the power-off it asked for, SLEEP_END_OFF_ */
    bool powered;           /* on a power input at some time of it */
    unsigned char hours;    /* hourly_mv taken, on battery from its start */
    struct sleep_log_battery start, stop;
    short hourly_mv[SLEEP_LOG_HOURS];
#ifdef HAVE_SLEEP_32KHZ
    /* its time at 32 kHz (sleep32.h), which current_tick doesn't count:
       begun and ended leave it out, the hours count it */
    long deep_ticks;
    unsigned short deep_n;  /* times there */
    /* what woke it there each time, by SLEEP32_BY_'s bits in their order;
       several may come at once */
    unsigned short deep_woke[8];
    unsigned char deep_last; /* the last time's SLEEP32_BY_ */
    unsigned char deep_why;  /* the last refusal's SLEEP32_WHY_, or
                                SLEEP32_WHY_NONE */
    /* the battery read at once as it first went there and as it last
       woke: the filter takes no reading there */
    short deep_mv_first, deep_mv_last;
    signed char deep_level_first, deep_level_last; /* their levels, % */
    /* the wake by the wheel, which ends it: how its press was found,
       sleep32.h's struct sleep32_press, its next as the sleep ended */
    unsigned char press_query, press_next, press_held, press_tries;
    unsigned short press_usec;
#endif
};
/* The ended sleeps not yet written, oldest first, then, with going_on, a
   copy of the one going on (its end not SLEEP_END_USE) if USB is connected
   or a power-off is on its way, as at the flushes that write them: their
   number, max at most. Not going_on at a sleep's own flush (SYS_SLEEP_FLUSH),
   where that sleep has just begun, on a charger's USB power too. From a
   thread of the CPU, as health.log's flush. */
int powermgmt_sleep_log(struct sleep_log *logs, int max, bool going_on);
/* the ended ones the last call gave, written: dropped */
void powermgmt_sleep_log_written(void);
#endif
void cancel_shutdown(void);
void shutdown_hw(enum shutdown_type sd_type);
void sys_poweroff(void);
void sys_reboot(void);
/* Returns true if the system should force shutdown for some reason -
 * eg. low battery */
bool query_force_shutdown(void);
#ifdef HAVE_ACCESSORY_SUPPLY
void accessory_supply_set(bool);
#endif
#ifdef HAVE_LINEOUT_POWEROFF
void lineout_set(bool);
#endif

#endif /* _POWERMGMT_H_ */
