/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hazel_os: minimal OS abstraction used by the hazel core so it stays portable
 * across the Zephyr backend and the PC sim backend. INTERNAL header - lives
 * with the source, not in include/.
 */
#ifndef HAZEL_OS_H_
#define HAZEL_OS_H_

#include <stddef.h>
#include <stdint.h>

void hazel_os_sleep_ms(uint32_t ms);
void *hazel_os_malloc(size_t sz);
void hazel_os_free(void *p);
void hazel_os_log(const char *level, const char *fmt, ...);

#define HAZEL_LOG_INF(...) hazel_os_log("INF", __VA_ARGS__)
#define HAZEL_LOG_WRN(...) hazel_os_log("WRN", __VA_ARGS__)
#define HAZEL_LOG_ERR(...) hazel_os_log("ERR", __VA_ARGS__)

#endif /* HAZEL_OS_H_ */
