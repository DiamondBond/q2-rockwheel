/* tests/fatsearch: tools/fstest's thread.h, but for the yields fat.c gives,
   which the test counts (test_fatsearch.c) */
#ifndef THREAD_H
#define THREAD_H
#include "mutex.h"
void yield(void);
#endif
