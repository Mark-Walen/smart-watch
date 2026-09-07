/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/recorder.h>
#include <watch/audio_session.h>
#include <watch/aec.h>
#include <watch/haptics.h>
#include <watch/storage.h>

#include <errno.h>
#include <string.h>
#include <zephyr/audio/codec.h>
#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/fs/fs.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(watch_recorder, LOG_LEVEL_INF);

#define PCM_BLOCK_SIZE 320U
#define PCM_BLOCK_COUNT 64U
#define WAV_HEADER_SIZE 44U
#define SAMPLE_RATE_HZ 16000U
#define RECORDER_STACK_SIZE 3072

struct pcm_block {
	void *fifo_reserved;
	uint32_t length;
	uint8_t data[PCM_BLOCK_SIZE];
};

K_MEM_SLAB_DEFINE(pcm_slab, sizeof(struct pcm_block), PCM_BLOCK_COUNT, 4);
K_FIFO_DEFINE(pcm_fifo);
K_SEM_DEFINE(recorder_wake, 0, 1);
K_MUTEX_DEFINE(recorder_status_lock);
K_THREAD_STACK_DEFINE(recorder_stack, RECORDER_STACK_SIZE);
static struct k_thread recorder_thread;
static struct watch_recorder_status recorder_status;
static atomic_t recorder_initialized;
static atomic_t recording_requested;

static void put_le16(uint8_t *dst, uint16_t value)
{
	dst[0] = value;
	dst[1] = value >> 8;
}

static void put_le32(uint8_t *dst, uint32_t value)
{
	dst[0] = value;
	dst[1] = value >> 8;
	dst[2] = value >> 16;
	dst[3] = value >> 24;
}

static void make_wav_header(uint8_t header[WAV_HEADER_SIZE], uint32_t pcm_bytes)
{
	memcpy(header, "RIFF", 4);
	put_le32(&header[4], 36U + pcm_bytes);
	memcpy(&header[8], "WAVEfmt ", 8);
	put_le32(&header[16], 16);
	put_le16(&header[20], 1);
	put_le16(&header[22], 1);
	put_le32(&header[24], SAMPLE_RATE_HZ);
	put_le32(&header[28], SAMPLE_RATE_HZ * 2U);
	put_le16(&header[32], 2);
	put_le16(&header[34], 16);
	memcpy(&header[36], "data", 4);
	put_le32(&header[40], pcm_bytes);
}

static int finalize_wav(struct fs_file_t *file, uint32_t pcm_bytes)
{
	uint8_t header[WAV_HEADER_SIZE];
	int ret = fs_seek(file, 0, FS_SEEK_SET);

	if (ret == 0) {
		make_wav_header(header, pcm_bytes);
		ret = fs_write(file, header, sizeof(header)) == sizeof(header) ? 0 : -EIO;
	}
	if (ret == 0) {
		ret = fs_sync(file);
	}
	return ret;
}

static void set_state(enum watch_recorder_state state, int error)
{
	k_mutex_lock(&recorder_status_lock, K_FOREVER);
	recorder_status.state = state;
	recorder_status.last_error = error;
	k_mutex_unlock(&recorder_status_lock);
}

static void rx_done(const struct device *dev, uint8_t *buffer, uint32_t length, void *user_data)
{
	struct pcm_block *block;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);
	(void)sys_cache_data_invd_range(buffer, length);
	if (!atomic_get(&recording_requested) || length > PCM_BLOCK_SIZE ||
	    k_mem_slab_alloc(&pcm_slab, (void **)&block, K_NO_WAIT) != 0) {
		if (k_mutex_lock(&recorder_status_lock, K_NO_WAIT) == 0) {
			recorder_status.dropped_blocks++;
			k_mutex_unlock(&recorder_status_lock);
		}
		return;
	}
	block->length = length;
	memcpy(block->data, buffer, length);
	k_fifo_put(&pcm_fifo, block);
}

static void drain_fifo(void)
{
	struct pcm_block *block;
	while ((block = k_fifo_get(&pcm_fifo, K_NO_WAIT)) != NULL) {
		k_mem_slab_free(&pcm_slab, block);
	}
}

static void recorder_entry(void *a, void *b, void *c)
{
	const struct device *codec = DEVICE_DT_GET(DT_ALIAS(codec0));

	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	for (;;) {
		k_sem_take(&recorder_wake, K_FOREVER);
		if (!atomic_get(&recording_requested)) {
			continue;
		}
		set_state(WATCH_RECORDER_STARTING, 0);
		int ret = watch_audio_session_acquire(WATCH_AUDIO_MICROPHONE);
		struct fs_file_t file;
		char path[sizeof(recorder_status.path)] = {0};
		uint32_t pcm_bytes = 0;
		bool file_open = false;

		if (ret == 0) {
			ret = watch_storage_open_unique(&file, "MIC", "WAV", path, sizeof(path));
			file_open = ret == 0;
		}
		if (ret == 0) {
			uint8_t header[WAV_HEADER_SIZE];
			make_wav_header(header, 0);
			ret = fs_write(&file, header, sizeof(header)) == sizeof(header) ? 0 : -EIO;
		}
		if (ret == 0) {
			ret = audio_codec_start(codec, AUDIO_DAI_DIR_RX);
		}
		if (ret < 0) {
			atomic_clear(&recording_requested);
			if (file_open) {
				(void)fs_close(&file);
			}
			set_state(WATCH_RECORDER_ERROR, ret);
			watch_audio_session_release(WATCH_AUDIO_MICROPHONE);
			continue;
		}
		k_mutex_lock(&recorder_status_lock, K_FOREVER);
		recorder_status.state = WATCH_RECORDER_RECORDING;
		strncpy(recorder_status.path, path, sizeof(recorder_status.path) - 1);
		recorder_status.pcm_bytes = 0;
		recorder_status.dropped_blocks = 0;
		recorder_status.suppressed_blocks = 0;
		k_mutex_unlock(&recorder_status_lock);
		LOG_INF("Recording started: %s", path);

		while (atomic_get(&recording_requested)) {
			struct pcm_block *block = k_fifo_get(&pcm_fifo, K_MSEC(100));
			if (block == NULL) {
				continue;
			}
			if (watch_haptics_sample_contaminated(k_uptime_get())) {
				/* Reject mechanically coupled motor energy. This is explicit
				 * loss suppression, not a claim of reconstructing covered audio.
				 */
				memset(block->data, 0, block->length);
				k_mutex_lock(&recorder_status_lock, K_FOREVER);
				recorder_status.suppressed_blocks++;
				k_mutex_unlock(&recorder_status_lock);
			} else if (watch_audio_speaker_active() && watch_audio_aec_enabled()) {
				watch_aec_process_capture((int16_t *)block->data,
							  block->length / sizeof(int16_t));
			}
			ssize_t written = fs_write(&file, block->data, block->length);
			uint32_t length = block->length;
			k_mem_slab_free(&pcm_slab, block);
			if (written != length) {
				ret = written < 0 ? (int)written : -EIO;
				atomic_clear(&recording_requested);
				break;
			}
			pcm_bytes += length;
			k_mutex_lock(&recorder_status_lock, K_FOREVER);
			recorder_status.pcm_bytes = pcm_bytes;
			k_mutex_unlock(&recorder_status_lock);
		}

		set_state(WATCH_RECORDER_STOPPING, ret);
		(void)audio_codec_stop(codec, AUDIO_DAI_DIR_RX);
		drain_fifo();
		int final_ret = finalize_wav(&file, pcm_bytes);
		(void)fs_close(&file);
		watch_audio_session_release(WATCH_AUDIO_MICROPHONE);
		ret = ret < 0 ? ret : final_ret;
		set_state(ret == 0 ? WATCH_RECORDER_IDLE : WATCH_RECORDER_ERROR, ret);
		LOG_INF("Recording stopped: %s bytes=%u result=%d", path, pcm_bytes, ret);
	}
}

int watch_recorder_init(void)
{
	const struct device *codec = DEVICE_DT_GET(DT_ALIAS(codec0));
	struct audio_codec_cfg config = {
		.dai_type = AUDIO_DAI_TYPE_PCM,
		.dai_cfg.pcm.dir = AUDIO_DAI_DIR_RX,
		.dai_cfg.pcm.pcm_width = AUDIO_PCM_WIDTH_16_BITS,
		.dai_cfg.pcm.channels = 1,
		.dai_cfg.pcm.block_size = PCM_BLOCK_SIZE,
		.dai_cfg.pcm.samplerate = AUDIO_PCM_RATE_16K,
		.dai_route = AUDIO_ROUTE_CAPTURE,
	};
	int ret;

	(void)watch_aec_init();
	if (!watch_storage_is_ready()) {
		set_state(WATCH_RECORDER_UNAVAILABLE, -ENODEV);
		return -ENODEV;
	}
	ret = device_is_ready(codec) ? 0 : device_init(codec);
	if (ret == 0) {
		ret = audio_codec_configure(codec, &config);
	}
	if (ret == 0) {
		ret = audio_codec_register_done_callback(codec, NULL, NULL, rx_done, NULL);
	}
	if (ret < 0) {
		set_state(WATCH_RECORDER_UNAVAILABLE, ret);
		return ret;
	}
	set_state(WATCH_RECORDER_IDLE, 0);
	atomic_set(&recorder_initialized, 1);
	k_thread_create(&recorder_thread, recorder_stack, K_THREAD_STACK_SIZEOF(recorder_stack),
			recorder_entry, NULL, NULL, NULL, 5, 0, K_NO_WAIT);
	k_thread_name_set(&recorder_thread, "mic_recorder");
	return 0;
}

int watch_recorder_start(void)
{
	if (!atomic_get(&recorder_initialized)) {
		return -ENODEV;
	}
	if (!atomic_cas(&recording_requested, 0, 1)) {
		return -EALREADY;
	}
	k_sem_give(&recorder_wake);
	return 0;
}

int watch_recorder_stop(void)
{
	if (!atomic_cas(&recording_requested, 1, 0)) {
		return -EALREADY;
	}
	return 0;
}

int watch_recorder_toggle(void)
{
	return atomic_get(&recording_requested) ? watch_recorder_stop() : watch_recorder_start();
}

bool watch_recorder_is_recording(void)
{
	return atomic_get(&recording_requested) != 0;
}

void watch_recorder_get_status(struct watch_recorder_status *status)
{
	if (status == NULL) {
		return;
	}
	k_mutex_lock(&recorder_status_lock, K_FOREVER);
	*status = recorder_status;
	k_mutex_unlock(&recorder_status_lock);
}
