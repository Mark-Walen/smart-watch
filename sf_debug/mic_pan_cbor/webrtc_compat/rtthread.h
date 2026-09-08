/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MIC_PAN_WEBRTC_COMPAT_RTTHREAD_H_
#define MIC_PAN_WEBRTC_COMPAT_RTTHREAD_H_

#include <stdint.h>
#include <zephyr/init.h>
#include <zephyr/sys/__assert.h>

typedef uint32_t rt_uint32_t;

#define RT_ASSERT(condition) __ASSERT_NO_MSG(condition)
#define INIT_COMPONENT_EXPORT(function) \
	SYS_INIT(function, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY)

#endif
