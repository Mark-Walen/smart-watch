/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hazel_os sim backend: standard C + Windows/POSIX sleep. Used by the PC
 * (MinGW + SDL2) LVGL simulator.
 */
#include "hazel_os.h"

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

void hazel_os_sleep_ms(uint32_t ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    usleep(ms * 1000);
#endif
}

void *hazel_os_malloc(size_t sz)
{
    return malloc(sz);
}

void hazel_os_free(void *p)
{
    free(p);
}

void hazel_os_log(const char *level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("[hazel][%s] ", level);
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
}
