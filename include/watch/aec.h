/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_AEC_H_
#define WATCH_AEC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct watch_aec_status {
	bool enabled;
	bool reference_available;
	uint32_t reference_underruns;
	uint32_t processed_samples;
};

int watch_aec_init(void);
void watch_aec_set_enabled(bool enabled);
void watch_aec_feed_reference(const int16_t *speaker_pcm, size_t samples);
void watch_aec_process_capture(int16_t *microphone_pcm, size_t samples);
void watch_aec_get_status(struct watch_aec_status *status);

#endif
