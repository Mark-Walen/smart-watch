/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/speaker.h>
#include <watch/audio_session.h>
#include <watch/aec.h>

int watch_speaker_session_begin(void)
{
	return watch_audio_session_acquire(WATCH_AUDIO_SPEAKER);
}

void watch_speaker_feed_aec_reference(const int16_t *pcm, size_t samples)
{
	watch_aec_feed_reference(pcm, samples);
}

void watch_speaker_session_end(void)
{
	watch_audio_session_release(WATCH_AUDIO_SPEAKER);
}
