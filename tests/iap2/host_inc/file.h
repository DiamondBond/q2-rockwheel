/* The host test's stand-in for the firmware's file.h: the host's own,
 * open and close counted by the test (files left open) */
#pragma once
#include <fcntl.h>
#include <unistd.h>
int test_open(const char *path, int flags, ...);
int test_close(int fd);
#define open  test_open
#define close test_close
