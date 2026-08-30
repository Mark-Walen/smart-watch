/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/audio_session.h>
#include <watch/aec.h>

#include <errno.h>
#include <zephyr/kernel.h>

K_MUTEX_DEFINE(audio_session_lock);
static enum watch_audio_owner current_owner;
static bool microphone_active;
static bool speaker_active;
static bool aec_enabled = true;

int watch_audio_session_acquire(enum watch_audio_owner owner)
{
	int ret = 0;

	k_mutex_lock(&audio_session_lock, K_FOREVER);
	if (owner == WATCH_AUDIO_NONE) {
		ret = -EINVAL;
	} else if (!aec_enabled && current_owner != WATCH_AUDIO_NONE && current_owner != owner) {
		ret = -EBUSY;
	} else {
		if (owner == WATCH_AUDIO_MICROPHONE) microphone_active = true;
		if (owner == WATCH_AUDIO_SPEAKER) speaker_active = true;
		current_owner = microphone_active ? WATCH_AUDIO_MICROPHONE : WATCH_AUDIO_SPEAKER;
	}
	k_mutex_unlock(&audio_session_lock);
	return ret;
}

void watch_audio_session_release(enum watch_audio_owner owner)
{
	k_mutex_lock(&audio_session_lock, K_FOREVER);
	if (owner == WATCH_AUDIO_MICROPHONE) microphone_active = false;
	if (owner == WATCH_AUDIO_SPEAKER) speaker_active = false;
	current_owner = microphone_active ? WATCH_AUDIO_MICROPHONE :
			(speaker_active ? WATCH_AUDIO_SPEAKER : WATCH_AUDIO_NONE);
	k_mutex_unlock(&audio_session_lock);
}

enum watch_audio_owner watch_audio_session_owner(void)
{
	return current_owner;
}

bool watch_audio_speaker_active(void)
{
	return speaker_active;
}

void watch_audio_set_aec_enabled(bool enabled)
{
	k_mutex_lock(&audio_session_lock, K_FOREVER);
	aec_enabled = enabled;
	k_mutex_unlock(&audio_session_lock);
	watch_aec_set_enabled(enabled);
}

bool watch_audio_aec_enabled(void)
{
	return aec_enabled;
}
