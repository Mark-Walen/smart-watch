/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_LIGHT_H_
#define WATCH_LIGHT_H_

#include <stdint.h>

struct watch_light_sample {
	int64_t timestamp_ms;
	double lux;
	uint32_t flags;
};

int watch_light_init(void);
int watch_light_read(struct watch_light_sample *sample);

#endif
