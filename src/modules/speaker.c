/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/speaker.h>
#include <watch/audio_session.h>
#include <watch/aec.h>

#include <errno.h>
#include <zephyr/audio/codec.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(watch_speaker, LOG_LEVEL_INF);

#define SPEAKER_BLOCK_SIZE 320U
#define SPEAKER_DIAGNOSTIC_BLOCKS 200U
#define SPEAKER_VOLUME_LOW 8
#define SPEAKER_VOLUME_HIGH 15
#define SPEAKER_STACK_SIZE 1536

enum speaker_test_mode {
	SPEAKER_TEST_PA_ONLY,
	SPEAKER_TEST_SILENCE,
	SPEAKER_TEST_TONE_LOW,
	SPEAKER_TEST_TONE_HIGH,
	SPEAKER_TEST_COUNT,
};

static const char *const speaker_test_names[] = {
	"PA only, DAC and DMA disabled",
	"silence (PA enabled)",
	"1 kHz tone, low volume",
	"1 kHz tone, high volume",
};

static const int16_t sine_1khz_16k[] = {
	0, 6140, 11380, 14828, 16049, 14828, 11380, 6140,
	0, -6140, -11380, -14828, -16049, -14828, -11380, -6140,
};

static uint8_t __aligned(4) speaker_silence[SPEAKER_BLOCK_SIZE];
static uint8_t __aligned(4) speaker_tone[SPEAKER_BLOCK_SIZE];

K_SEM_DEFINE(speaker_playback_done, 0, 1);
K_SEM_DEFINE(speaker_request, 0, 1);
K_THREAD_STACK_DEFINE(speaker_stack, SPEAKER_STACK_SIZE);
static struct k_thread speaker_thread;
static atomic_t speaker_initialized;
static atomic_t speaker_busy;
static enum speaker_test_mode speaker_requested_test;
static enum speaker_test_mode speaker_next_diagnostic;
static const uint8_t *speaker_stream_data;
static size_t speaker_offset;
static uint32_t speaker_blocks_remaining;
static uint8_t speaker_drain_count;
static int speaker_stream_error;

static int speaker_run_test(enum speaker_test_mode mode);

static int speaker_run_pa_only(void)
{
	static const struct gpio_dt_spec pa =
		GPIO_DT_SPEC_GET(DT_ALIAS(codec0), pa_power_gpios);
	int ret;

	if (!atomic_cas(&speaker_busy, 0, 1)) {
		return -EBUSY;
	}
	ret = watch_speaker_session_begin();
	if (ret < 0) {
		goto out_busy;
	}
	if (!gpio_is_ready_dt(&pa)) {
		ret = -ENODEV;
		goto out_session;
	}

	ret = gpio_pin_configure_dt(&pa, GPIO_OUTPUT_ACTIVE);
	if (ret == 0) {
		LOG_INF("Speaker diagnostic started: %s", speaker_test_names[SPEAKER_TEST_PA_ONLY]);
		k_sleep(K_SECONDS(3));
		ret = gpio_pin_set_dt(&pa, 0);
		LOG_INF("Speaker diagnostic finished: %s result=%d",
			speaker_test_names[SPEAKER_TEST_PA_ONLY], ret);
	}

out_session:
	watch_speaker_session_end();
out_busy:
	atomic_clear(&speaker_busy);
	return ret;
}

static void tx_done(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	/* The SF32 codec exposes the half-buffer that has just completed through
	 * audio_codec_write(). Refill it immediately in the DMA callback, as the
	 * upstream SiFli codec sample does. Deferring this copy to a thread can
	 * miss the next boundary and replay stale data as a periodic "da" sound.
	 */
	if (speaker_blocks_remaining > 0U) {
		speaker_stream_error = audio_codec_write(
			dev, (uint8_t *)&speaker_stream_data[speaker_offset], SPEAKER_BLOCK_SIZE);
		if (speaker_stream_error < 0) {
			k_sem_give(&speaker_playback_done);
			return;
		}
		speaker_blocks_remaining--;
		return;
	}

	speaker_stream_error = audio_codec_write(dev, speaker_silence, SPEAKER_BLOCK_SIZE);
	if (speaker_stream_error < 0 || ++speaker_drain_count == 2U) {
		k_sem_give(&speaker_playback_done);
	}
}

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

static void speaker_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);

	for (;;) {
		k_sem_take(&speaker_request, K_FOREVER);
		if (speaker_requested_test == SPEAKER_TEST_PA_ONLY) {
			(void)speaker_run_pa_only();
		} else {
			(void)speaker_run_test(speaker_requested_test);
		}
	}
}

int watch_speaker_init(void)
{
	int16_t *tone = (int16_t *)speaker_tone;

	if (!atomic_cas(&speaker_initialized, 0, 1)) {
		return 0;
	}
	for (size_t i = 0; i < ARRAY_SIZE(speaker_tone) / sizeof(*tone); i++) {
		tone[i] = sine_1khz_16k[i % ARRAY_SIZE(sine_1khz_16k)];
	}

	k_thread_create(&speaker_thread, speaker_stack, K_THREAD_STACK_SIZEOF(speaker_stack),
			speaker_entry, NULL, NULL, NULL, 5, 0, K_NO_WAIT);
	k_thread_name_set(&speaker_thread, "speaker_test");
	return 0;
}

static int speaker_run_test(enum speaker_test_mode mode)
{
	const struct device *codec = DEVICE_DT_GET(DT_ALIAS(codec0));
	struct audio_codec_cfg config = {
		.dai_type = AUDIO_DAI_TYPE_PCM,
		.dai_cfg.pcm.dir = AUDIO_DAI_DIR_TX,
		.dai_cfg.pcm.pcm_width = AUDIO_PCM_WIDTH_16_BITS,
		.dai_cfg.pcm.channels = 1,
		.dai_cfg.pcm.block_size = SPEAKER_BLOCK_SIZE,
		.dai_cfg.pcm.samplerate = AUDIO_PCM_RATE_16K,
		.dai_route = AUDIO_ROUTE_PLAYBACK,
	};
	audio_property_value_t volume = {
		.vol = mode == SPEAKER_TEST_TONE_LOW ? SPEAKER_VOLUME_LOW : SPEAKER_VOLUME_HIGH,
	};
	bool codec_started = false;
	int ret;

	if (mode == SPEAKER_TEST_PA_ONLY || mode >= SPEAKER_TEST_COUNT) {
		return -EINVAL;
	}

	if (!atomic_cas(&speaker_busy, 0, 1)) {
		return -EBUSY;
	}

	ret = watch_speaker_session_begin();
	if (ret < 0) {
		goto out_busy;
	}

	if (!device_is_ready(codec)) {
		ret = device_init(codec);
		if (ret < 0) {
			goto out_session;
		}
	}

	ret = audio_codec_configure(codec, &config);
	if (ret == 0) {
		ret = audio_codec_register_done_callback(codec, tx_done, NULL, NULL, NULL);
	}
	if (ret == 0) {
		k_sem_reset(&speaker_playback_done);
		speaker_offset = 0;
		speaker_stream_data = mode == SPEAKER_TEST_SILENCE ? speaker_silence : speaker_tone;
		speaker_blocks_remaining = SPEAKER_DIAGNOSTIC_BLOCKS;
		speaker_drain_count = 0;
		speaker_stream_error = 0;
		ret = audio_codec_start(codec, AUDIO_DAI_DIR_TX);
		codec_started = ret == 0;
	}
	if (ret == 0) {
		ret = audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME,
					       AUDIO_CHANNEL_ALL, volume);
	}
	if (ret < 0) {
		if (codec_started) {
			(void)audio_codec_stop(codec, AUDIO_DAI_DIR_TX);
		}
		goto out_session;
	}

	LOG_INF("Speaker diagnostic started: %s volume=%d", speaker_test_names[mode], volume.vol);
	ret = k_sem_take(&speaker_playback_done, K_MSEC(3500));
	if (ret == 0 && speaker_stream_error < 0) {
		ret = speaker_stream_error;
	}
	(void)audio_codec_stop(codec, AUDIO_DAI_DIR_TX);
	(void)audio_codec_register_done_callback(codec, NULL, NULL, NULL, NULL);
	LOG_INF("Speaker diagnostic finished: %s result=%d", speaker_test_names[mode], ret);

out_session:
	watch_speaker_session_end();
out_busy:
	atomic_clear(&speaker_busy);
	return ret;
}

int watch_speaker_test_hey_blue(void)
{
	return -ENOTSUP;
}

int watch_speaker_request_hey_blue(void)
{
	return -ENOTSUP;
}

int watch_speaker_request_next_diagnostic(void)
{
	enum speaker_test_mode mode;

	if (!atomic_get(&speaker_initialized)) {
		return -ENODEV;
	}
	if (atomic_get(&speaker_busy) || k_sem_count_get(&speaker_request) != 0) {
		return -EBUSY;
	}

	mode = speaker_next_diagnostic;
	speaker_next_diagnostic = (mode + 1) % SPEAKER_TEST_COUNT;
	speaker_requested_test = mode;
	LOG_INF("Speaker diagnostic queued: %s", speaker_test_names[mode]);
	k_sem_give(&speaker_request);
	return 0;
}
