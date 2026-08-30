/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_AUDIO_SESSION_H_
#define WATCH_AUDIO_SESSION_H_

#include <stdbool.h>

enum watch_audio_owner {
	WATCH_AUDIO_NONE,
	WATCH_AUDIO_MICROPHONE,
	WATCH_AUDIO_SPEAKER,
};

int watch_audio_session_acquire(enum watch_audio_owner owner);
void watch_audio_session_release(enum watch_audio_owner owner);
enum watch_audio_owner watch_audio_session_owner(void);
bool watch_audio_speaker_active(void);
void watch_audio_set_aec_enabled(bool enabled);
bool watch_audio_aec_enabled(void);

#endif
