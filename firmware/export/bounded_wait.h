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
#ifndef _BOUNDED_WAIT_H_
#define _BOUNDED_WAIT_H_

#include <stdbool.h>
#include <stdint.h>
#include "system.h"

/* A spin on hardware that a fault could make endless: true once cond
   holds, false if it still doesn't after usecs. By the microsecond timer,
   where there is one, else by counted 1 us delays (each at least that);
   in any context, interrupts on or off. cond is read once more at the
   bound, so time lost to an interrupt just before it is no timeout. The
   timer's 32 bits wrap: its differences are taken in 32 bits. */
#ifdef USEC_TIMER
#define BOUNDED_WAIT(cond, usecs)                                       \
    ({  bool _bw_ok = true;                                             \
        if (!(cond))                                                    \
        {                                                               \
            const uint32_t _bw_start = USEC_TIMER;                      \
            while (!(cond))                                             \
            {                                                           \
                if ((uint32_t)(USEC_TIMER - _bw_start)                  \
                    >= (uint32_t)(usecs))                               \
                {                                                       \
                    _bw_ok = (cond);                                    \
                    break;                                              \
                }                                                       \
            }                                                           \
        }                                                               \
        _bw_ok; })
#else
#define BOUNDED_WAIT(cond, usecs)                                       \
    ({  bool _bw_ok = true;                                             \
        for (unsigned long _bw_us = 0; !(cond); _bw_us++)               \
        {                                                               \
            if (_bw_us >= (unsigned long)(usecs))                       \
            {                                                           \
                _bw_ok = (cond);                                        \
                break;                                                  \
            }                                                           \
            udelay(1);                                                  \
        }                                                               \
        _bw_ok; })
#endif

#endif /* _BOUNDED_WAIT_H_ */
