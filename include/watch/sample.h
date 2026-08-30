/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_SAMPLE_H_
#define WATCH_SAMPLE_H_

#include <stdint.h>

enum watch_sample_flags {
	WATCH_SAMPLE_VALID = 1U << 0,
	WATCH_SAMPLE_HAPTIC_CONTAMINATED = 1U << 1,
};

struct watch_vec3_sample {
	int64_t timestamp_ms;
	double x;
	double y;
	double z;
	double filtered_x;
	double filtered_y;
	double filtered_z;
	uint32_t flags;
};

#endif
