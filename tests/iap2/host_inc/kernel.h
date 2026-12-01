/* The host test's stand-in for the firmware's kernel.h: a tick the test
 * moves on */
#pragma once
#define HZ 100
extern long current_tick;
#define TIME_AFTER(a, b)  ((long)(b) - (long)(a) < 0)
#define TIME_BEFORE(a, b) TIME_AFTER(b, a)
void yield(void);
