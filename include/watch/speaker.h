/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_SPEAKER_H_
#define WATCH_SPEAKER_H_

#include <stddef.h>
#include <stdint.h>

/* Session ABI for the GUI/audio player. Playback implementation follows
 * after the microphone/storage path is validated.
 */
int watch_speaker_session_begin(void);
void watch_speaker_feed_aec_reference(const int16_t *pcm, size_t samples);
void watch_speaker_session_end(void);

/* Play the embedded 16 kHz mono prompt once and return after the DAC drains. */
int watch_speaker_init(void);
int watch_speaker_test_hey_blue(void);
int watch_speaker_request_hey_blue(void);
int watch_speaker_request_next_diagnostic(void);

#endif
