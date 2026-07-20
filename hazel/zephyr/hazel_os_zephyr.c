/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hazel_os Zephyr backend: maps the portable hazel_os abstraction onto Zephyr
 * kernel APIs.
 */
#include "../src/hazel_os.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <stdarg.h>
#include <stdio.h>

void hazel_os_sleep_ms(uint32_t ms)
{
    k_msleep(ms);
}

void *hazel_os_malloc(size_t sz)
{
    return k_malloc(sz);
}

void hazel_os_free(void *p)
{
    k_free(p);
}

void hazel_os_log(const char *level, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printk("[hazel][%s] %s\n", level, buf);
}
