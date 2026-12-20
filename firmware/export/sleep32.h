/***************************************************************************
 *             __________               __   ___.
 *   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
 *   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
 *   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
 *   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
 *                     \/            \/     \/    \/            \/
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
#ifndef _SLEEP32_H_
#define _SLEEP32_H_

#include "config.h"

#ifdef HAVE_SLEEP_32KHZ
#include <stdbool.h>
#include <time.h>

/* The sleep at 32 kHz, as Apple's firmware sleeps, until an interrupt: the
   PP502x's on the iPod Video and the iPod photo (sleep32-ipod.c) stops the
   CPU on the 32 kHz clock with the 24 MHz oscillator off, the COP parked,
   SDRAM in self-refresh and most device clocks gated; the S5L8702's
   (sleep32-6g.c) the same on the PMU's 32 kHz clock, its PLLs and 12 MHz
   crystal off, its codec powered down. The tick and the microsecond timer
   stop meanwhile: current_tick doesn't count that time, the RTC's seconds
   tell it. What wakes it: Hold either way, the headphones in or out, USB, a
   charger on the dock connector, on the photo FireWire and a remote on its
   remote connector too, the wheel with Hold off (the PP: its controller's
   lines, a touch or a press; the S5L8702: a press, by the PMU's line), and
   the PMU's interrupt line: its alarm, armed for each sleep only and put
   off again at each wake, or another of its events that Apple's firmware
   left unmasked (the S5L8702's: those Rockbox serves). */

enum sleep32_status
{
    SLEEP32_WOKE,       /* slept, and woke */
    SLEEP32_NOT_NOW,    /* not entered: a condition unmet (why), nothing
                           changed */
    SLEEP32_NOT_24MHZ,  /* not entered: the clock wasn't the unboosted one
                           it sleeps from (the PP's 24 MHz, PLL off; the
                           S5L8702's 54 MHz on PLL2) */
    SLEEP32_NO_REFRESH, /* not entered: SDRAM didn't take self-refresh (the
                           PP), or the 32 kHz clock wasn't taken (the
                           S5L8702, which then, or after a wake whose way
                           out ran out of a wait, tries no more until a
                           restart) */
};

/* Why it wasn't entered: sleep32_sleep()'s, then powermgmt.c's own */
enum sleep32_why
{
    SLEEP32_WHY_NONE = 0,
    SLEEP32_WHY_CLOCK,     /* not unboosted at the clock it sleeps from */
    SLEEP32_WHY_POWER,     /* a power input */
    SLEEP32_WHY_DISK,      /* the disk powered */
    SLEEP32_WHY_SCREEN,    /* the LCD's controller (the Video's BCM) or
                              the LCD powered: asleep, it goes off as the
                              light's fade ends (backlight.c); the photo's
                              panel on, or switching */
    SLEEP32_WHY_SOUND,     /* PCM, or the codec out of standby */
    SLEEP32_WHY_HOLD,      /* a change of Hold the tick hasn't taken yet */
    SLEEP32_WHY_TIMER,     /* the user timer (pfn_timer) in use: nothing
                              would wake it on time */
    SLEEP32_WHY_CLICKER,   /* the clicker sounding, or Hold Clicks' pattern
                              under way (backlight.c): its PWM's clock is
                              gated and the tick its second pulse waits on
                              stops */
    SLEEP32_WHY_ACCESSORY, /* an accessory on the Video's or the classic's
                              dock connector, or the inline remote's line
                              low (the classic) */
    SLEEP32_WHY_PMU,       /* the PMU's registers unread, unwritten, or not
                              as Apple's firmware leaves them; or its clock
                              at a date it doesn't count to (unset); or an
                              event of its waiting (the S5L8702) */
    SLEEP32_WHY_CHANGED,   /* struct sleep32's still() said no */
    SLEEP32_WHY_FLUSH,     /* powermgmt.c's: the sleep's flush not done */
    SLEEP32_WHY_BATTERY,   /* ...under its level */
    SLEEP32_WHY_SOON,      /* ...a power-off due, or within a minute */
    SLEEP32_WHY_HELD,      /* ...a held Play's hold */
    SLEEP32_WHY_FAILED,    /* ...a failed try: given up for this sleep */
    SLEEP32_WHY_QUICK,     /* ...quick wakes in a row: given up so */
    SLEEP32_WHY_COUNT
};

/* What it found set as it woke, struct sleep32's woke: each bit's place
   is its index in powermgmt.h's sleep log */
#define SLEEP32_BY_WHEEL 0x01 /* the wheel's controller, a touch or press
                                 (the S5L8702: a press) */
#define SLEEP32_BY_HOLD  0x02
#define SLEEP32_BY_JACK  0x04 /* the headphones (the S5L8702: or the inline
                                 remote's line) */
#define SLEEP32_BY_USB   0x08
#define SLEEP32_BY_DOCK  0x10 /* a charger on the dock connector, or on the
                                 photo FireWire or an accessory's serial
                                 line there */
#define SLEEP32_BY_ALARM 0x20 /* the PMU's alarm */
#define SLEEP32_BY_PMU   0x40 /* another of the PMU's events (the S5L8702:
                                 an accessory's) */
#define SLEEP32_BY_OTHER 0x80 /* none of those seen, or on the photo its
                                 remote connector's line */
#define SLEEP32_BY_COUNT 8

/* A wake by the wheel: how the press that woke it was found
   (button_wheel_woke()), and what the next packet was where that matters,
   for the sleep's line */
enum sleep32_query
{
    SLEEP32_QUERY_NONE = 0, /* no wake by the wheel */
    SLEEP32_QUERY_HELD,     /* the controller asked: buttons held, the
                               wake's press, which goes on as at 24 MHz */
    SLEEP32_QUERY_NOTHING,  /* ...nothing held: a touch, or a press gone */
    SLEEP32_QUERY_SILENT,   /* ...no answer in its tries */
    SLEEP32_QUERY_PACKET,   /* a packet came before an answer: the next */
};
enum sleep32_next
{
    SLEEP32_NEXT_NONE = 0,  /* none waited for: the press was read */
    SLEEP32_NEXT_PENDING,   /* waited for, not come as the sleep ended */
    SLEEP32_NEXT_PRESS,     /* a button: the wake's press, which only
                               wakes it (button.c) */
    SLEEP32_NEXT_LIFT,      /* no finger, no button: lit, and the press
                               that only wakes it taken as the lost one */
    SLEEP32_NEXT_TOUCH_END, /* a touch, after no answer: so too */
    SLEEP32_NEXT_TOUCH,     /* a touch, after nothing held: the first press
                               still only wakes it, unless the touch lights
                               the screen before it */
    SLEEP32_NEXT_KEPT,      /* none waited for: a finger on the ring since
                               a press before the sleep, no lift seen, its
                               packet no use unless the query read a button
                               (it reads SLEEP32_NEXT_NONE then), or a
                               press came after (SLEEP32_NEXT_PRESS then) */
};
struct sleep32_press
{
    unsigned char query;  /* enum sleep32_query */
    unsigned char held;   /* the buttons the query read, BUTTON_ bits */
    unsigned char tries;  /* the query's */
    unsigned short usec;  /* the query's time, its tries' together */
};

struct sleep32
{
    /* in */
    long alarm;          /* the PMU's alarm after so many seconds, 1 or
                            more: a wake by the clock */
    bool (*still)(void); /* with interrupts off just before: false refuses */
    /* out */
    int status;          /* enum sleep32_status */
    int why;             /* enum sleep32_why, for SLEEP32_NOT_NOW */
    unsigned int woke;   /* SLEEP32_BY_ */
    bool rtc_read;       /* both RTC readings made */
    time_t rtc_before, rtc_after;
    int mv_before, mv_after; /* the battery read at once, -1 for none */
    struct sleep32_press press; /* after a wake by the wheel */
};

/* From the power thread, asleep with nothing left to do: the disk, PCM, the
   LCD's controller (BCM) or the LCD and the codec off (the S5L8702's is put
   down here), on battery, no timer user, unboosted. Returns s->status; with
   SLEEP32_WOKE, the use that woke it is served as it comes, but the
   wheel's packet that woke it is lost: its receiver had no clock, and the
   controller doesn't send it again. */
int sleep32_sleep(struct sleep32 *s);

/* button-clickwheel.c's, from sleep32_sleep() with interrupts off, after a
   wake by the wheel, whose packet was lost: the controller asked which
   buttons are held, as Apple's firmware asks after its sleep, and those
   taken as pressed, so that the wake's press only wakes it and its release
   ends that, as at 24 MHz. If nothing is held, or it doesn't answer, the
   next packet stands in: its button is the wake's press; with none, a
   lift's lights the screen and ends the rule, as the release of Select
   pressed off the ring or a quick tap's lift, the press taken as lost; a
   touch's does so only after no answer, as a finger on the ring with
   nothing held is no press, else only as it lights the screen, as any
   touch does. A packet that comes before an answer is that
   next one, and nothing more is asked. An answer that comes after the
   query's last wait reaches the wheel's interrupt, which takes its buttons
   as a packet's. With the finger whose press came before the sleep still on
   the ring, no lift seen, the lost packet was that finger's: no next packet
   stands in, and the wake is no use unless a button is held. How, in p.
   The S5L8702's sets its receiver up again, which sends the query, and its
   answer comes to the wheel's interrupt once interrupts are on: p is
   written there until SLEEP32_WHEEL_ANSWER_USEC after the call, and the
   caller waits that long for it, as an answer later than that is taken as
   a packet's buttons */
void button_wheel_woke(struct sleep32_press *p);
/* ...and what the next packet was since the last wake by the wheel: enum
   sleep32_next */
int button_wheel_next(void);
#if CONFIG_CPU == S5L8702
#define SLEEP32_WHEEL_ANSWER_USEC 20000
/* After any stay with Hold off but a wake by the wheel, from
   sleep32_sleep() with interrupts off: the receiver, which had no clock
   and may hold part of a packet, set up again as Hold's release sets it
   up */
void button_wheel_restart(void);
#endif
#endif /* HAVE_SLEEP_32KHZ */

#endif /* _SLEEP32_H_ */
