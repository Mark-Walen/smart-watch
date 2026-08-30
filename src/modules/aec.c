/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/aec.h>

#include <string.h>
#include <zephyr/kernel.h>

#define AEC_TAPS 64U
#define AEC_REFERENCE_SAMPLES 2048U
#define AEC_MU 0.12f
#define AEC_EPSILON 1000000.0f

K_MUTEX_DEFINE(aec_lock);
static float weights[AEC_TAPS];
static float history[AEC_TAPS];
static int16_t reference_ring[AEC_REFERENCE_SAMPLES];
static uint32_t reference_read;
static uint32_t reference_write;
static struct watch_aec_status aec_status;

int watch_aec_init(void)
{
	k_mutex_lock(&aec_lock, K_FOREVER);
	memset(weights, 0, sizeof(weights));
	memset(history, 0, sizeof(history));
	reference_read = 0;
	reference_write = 0;
	aec_status = (struct watch_aec_status){ .enabled = true };
	k_mutex_unlock(&aec_lock);
	return 0;
}

void watch_aec_set_enabled(bool enabled)
{
	k_mutex_lock(&aec_lock, K_FOREVER);
	aec_status.enabled = enabled;
	k_mutex_unlock(&aec_lock);
}

void watch_aec_feed_reference(const int16_t *speaker_pcm, size_t samples)
{
	if (speaker_pcm == NULL) {
		return;
	}
	k_mutex_lock(&aec_lock, K_FOREVER);
	for (size_t i = 0; i < samples; i++) {
		uint32_t next = (reference_write + 1U) % AEC_REFERENCE_SAMPLES;
		if (next == reference_read) {
			reference_read = (reference_read + 1U) % AEC_REFERENCE_SAMPLES;
		}
		reference_ring[reference_write] = speaker_pcm[i];
		reference_write = next;
	}
	aec_status.reference_available = reference_read != reference_write;
	k_mutex_unlock(&aec_lock);
}

void watch_aec_process_capture(int16_t *microphone_pcm, size_t samples)
{
	if (microphone_pcm == NULL) {
		return;
	}
	k_mutex_lock(&aec_lock, K_FOREVER);
	if (!aec_status.enabled) {
		k_mutex_unlock(&aec_lock);
		return;
	}
	for (size_t n = 0; n < samples; n++) {
		if (reference_read == reference_write) {
			aec_status.reference_underruns++;
			aec_status.reference_available = false;
			break;
		}
		float reference = reference_ring[reference_read];
		reference_read = (reference_read + 1U) % AEC_REFERENCE_SAMPLES;
		memmove(&history[1], &history[0], sizeof(history) - sizeof(history[0]));
		history[0] = reference;
		float estimate = 0.0f;
		float norm = AEC_EPSILON;
		for (size_t tap = 0; tap < AEC_TAPS; tap++) {
			estimate += weights[tap] * history[tap];
			norm += history[tap] * history[tap];
		}
		float error = (float)microphone_pcm[n] - estimate;
		float gain = AEC_MU * error / norm;
		for (size_t tap = 0; tap < AEC_TAPS; tap++) {
			weights[tap] += gain * history[tap];
		}
		if (error > 32767.0f) error = 32767.0f;
		if (error < -32768.0f) error = -32768.0f;
		microphone_pcm[n] = (int16_t)error;
		aec_status.processed_samples++;
	}
	aec_status.reference_available = reference_read != reference_write;
	k_mutex_unlock(&aec_lock);
}

void watch_aec_get_status(struct watch_aec_status *status)
{
	if (status == NULL) return;
	k_mutex_lock(&aec_lock, K_FOREVER);
	*status = aec_status;
	k_mutex_unlock(&aec_lock);
}
