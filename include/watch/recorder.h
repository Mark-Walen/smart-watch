/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_RECORDER_H_
#define WATCH_RECORDER_H_

#include <stdbool.h>
#include <stdint.h>

enum watch_recorder_state {
	WATCH_RECORDER_UNAVAILABLE,
	WATCH_RECORDER_IDLE,
	WATCH_RECORDER_STARTING,
	WATCH_RECORDER_RECORDING,
	WATCH_RECORDER_STOPPING,
	WATCH_RECORDER_ERROR,
};

struct watch_recorder_status {
	enum watch_recorder_state state;
	uint32_t pcm_bytes;
	uint32_t dropped_blocks;
	uint32_t suppressed_blocks;
	int last_error;
	char path[40];
};

int watch_recorder_init(void);
int watch_recorder_start(void);
int watch_recorder_stop(void);
int watch_recorder_toggle(void);
bool watch_recorder_is_recording(void);
void watch_recorder_get_status(struct watch_recorder_status *status);

#endif
