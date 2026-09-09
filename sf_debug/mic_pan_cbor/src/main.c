/* SPDX-License-Identifier: Apache-2.0 */

#include <watch/network.h>

#include <errno.h>
#include <limits.h>
#include <opus.h>
#include <webrtc/modules/audio_processing/aecm/include/echo_control_mobile.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <zephyr/audio/codec.h>
#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>

#include <register.h>

LOG_MODULE_REGISTER(mic_pan, LOG_LEVEL_INF);

#define SAMPLE_RATE_HZ 16000U
#define PCM_BLOCK_SIZE 320U
#define PCM_BLOCK_COUNT 64U
#define TX_DATA_SIZE 1280U
#define ADPCM_BLOCK_SIZE (PCM_BLOCK_SIZE / 4U)
#define ADPCM_CHUNK_SIZE TX_DATA_SIZE
#define AECM_FRAME_SAMPLES (PCM_BLOCK_SIZE / sizeof(int16_t))
#define AEC_DIAG_PCM_BLOCK_SIZE (PCM_BLOCK_SIZE / 2U)
#define AEC_DIAG_ADPCM_BLOCK_SIZE (AEC_DIAG_PCM_BLOCK_SIZE / 4U)
#define AECM_BLOCK_WIRE_SIZE (AEC_DIAG_ADPCM_BLOCK_SIZE * 3U)
#define AECM_CHUNK_SIZE (AECM_BLOCK_WIRE_SIZE * 10U)
#define AECM_DELAY_MS 40
#define MAX_STREAM_DURATION_MS 60000U
#define SERVER_PORT CONFIG_MIC_PAN_SERVER_PORT
#define CBOR_MAX 1536U
#define ADC_GAIN_DB 24
#define ADC_ROUGH_VOL ((ADC_GAIN_DB + 60) / 6)
#define ADC_FINE_VOL (((ADC_GAIN_DB + 60) % 6) << 1)
#define PLAYBACK_RING_SIZE 16384U
#define PLAYBACK_START_THRESHOLD 12800U
#define PLAYBACK_VOLUME_DB 8
#define OPUS_FRAME_SAMPLES 320U
#define OPUS_DECODER_STATE_SIZE 20480U
/*
 * The phone PAN uplink has multi-second stalls even though its average
 * throughput is sufficient for the 64 kbit/s ADPCM stream.  Keep enough
 * encoded audio queued to absorb a 7.68 s stall during the 20 s diagnostic.
 */
#define TX_DEPTH 48U

enum tx_kind { TX_ACK, TX_DATA, TX_END };
enum speaker_encoding { SPEAKER_ENCODING_ADPCM, SPEAKER_ENCODING_OPUS };

struct pcm_block {
	void *fifo_reserved;
	uint32_t length;
	uint8_t data[PCM_BLOCK_SIZE];
};

struct command {
	uint32_t id;
	uint32_t duration_ms;
	bool stream;
	bool button_trigger;
	bool aec;
};

struct tx_item {
	enum tx_kind kind;
	uint32_t id;
	uint32_t seq;
	uint32_t offset;
	uint32_t length;
	int32_t rc;
	uint8_t data[TX_DATA_SIZE];
};

struct capture_result {
	uint32_t id;
	uint32_t bytes;
	uint32_t wire_bytes;
	uint32_t dropped_blocks;
	uint32_t tx_dropped_blocks;
	uint32_t peak;
	uint32_t rms;
	uint32_t clip_count;
	uint32_t crc32;
	bool stream;
	bool aec;
	bool timed_out;
	uint32_t aec_frames;
	uint32_t aec_process_us_total;
	uint32_t aec_process_us_max;
	uint32_t aec_far_misses;
	uint32_t aec_errors;
};

K_MEM_SLAB_DEFINE(pcm_slab, sizeof(struct pcm_block), PCM_BLOCK_COUNT, 4);
K_FIFO_DEFINE(pcm_fifo);
K_MSGQ_DEFINE(command_queue, sizeof(struct command), 2, 4);
K_MSGQ_DEFINE(tx_queue, sizeof(struct tx_item), TX_DEPTH, 4);
K_MUTEX_DEFINE(socket_lock);
K_SEM_DEFINE(record_button_sem, 0, 1);
K_MSGQ_DEFINE(aec_far_queue, PCM_BLOCK_SIZE, 16, 4);
/* SiFli's full-duplex talkback example reserves 32 KiB for encode, decode and
 * mixing.  This diagnostic only decodes one mono stream, so 24 KiB leaves
 * useful system RAM while retaining substantial scratch-stack headroom.
 */
K_THREAD_STACK_DEFINE(mic_pan_net_stack, 24576);
/* WebRTC AECM's fixed-point FFT keeps several working arrays on the caller's
 * stack.  Full-duplex capture also owns the three-track ADPCM staging buffers.
 */
K_THREAD_STACK_DEFINE(mic_pan_capture_stack, 12288);
K_THREAD_STACK_DEFINE(mic_pan_tx_stack, 8192);

static struct k_thread net_thread;
static struct k_thread capture_thread;
static struct k_thread tx_thread;
static const struct device *codec;
static struct capture_result result;
static atomic_t capture_requested;
static atomic_t recording_state;
static int client_fd = -1;
static bool codec_prepared;
static uint8_t wire_frame[sizeof(uint32_t) + CBOR_MAX];
static const struct gpio_dt_spec record_button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static struct gpio_callback record_button_cb;
static uint8_t __aligned(4) playback_ring_data[PLAYBACK_RING_SIZE];
static uint8_t __aligned(4) playback_dma_block[PCM_BLOCK_SIZE];
static uint8_t __aligned(4) playback_decode_block[TX_DATA_SIZE * 4U];
static struct ring_buf playback_ring;
static atomic_t playback_running;
static atomic_t playback_input_ended;
static uint32_t playback_id;
static uint32_t playback_total_bytes;
static uint32_t playback_received_bytes;
static uint32_t playback_total_wire_bytes;
static uint32_t playback_received_wire_bytes;
static uint32_t playback_next_seq;
static uint32_t playback_crc32;
static uint32_t playback_underruns;
static uint32_t playback_overflows;
static uint32_t playback_callbacks;
static uint32_t playback_started_at_ms;
static uint32_t playback_buffer_waits;
static uint8_t playback_drain_blocks;
static bool playback_primed;
static int playback_error;
static enum speaker_encoding playback_encoding;
static uint8_t __aligned(8) playback_opus_state[OPUS_DECODER_STATE_SIZE];
static OpusDecoder *playback_opus_decoder;
static bool aecm_self_test_ok;
static atomic_t aec_capture_active;
static atomic_t aec_far_drops;
static atomic_t aec_speaker_end_pending;
K_SEM_DEFINE(playback_done, 0, 1);

static int send_speaker_reply(const char *op, uint32_t id, int rc);

BUILD_ASSERT(ADC_GAIN_DB >= -60 && ADC_GAIN_DB <= 30);

static bool aecm_self_test(void)
{
	int16_t silence[160] = { 0 };
	int16_t output[160];
	AecmConfig config = { .cngMode = 1, .echoMode = 3 };
	void *instance = WebRtcAecm_Create();
	bool ok = instance != NULL;

	if (ok) { ok = WebRtcAecm_Init(instance, SAMPLE_RATE_HZ) == 0; }
	if (ok) { ok = WebRtcAecm_set_config(instance, config) == 0; }
	if (ok) {
		ok = WebRtcAecm_BufferFarend(instance, silence, ARRAY_SIZE(silence)) ==
			ARRAY_SIZE(silence);
	}
	if (ok) {
		ok = WebRtcAecm_Process(instance, silence, NULL, output,
					 ARRAY_SIZE(silence), 0) == 0;
	}
	if (instance != NULL) { WebRtcAecm_Free(instance); }
	return ok;
}

struct ima_adpcm_state {
	int32_t predictor;
	int32_t index;
};

static struct ima_adpcm_state playback_adpcm;

static const int16_t ima_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
	34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130,
	143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449,
	494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
	1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
	4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
	11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
	27086, 29794, 32767,
};

static const int8_t ima_index_table[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8,
};

static uint8_t ima_adpcm_encode_sample(struct ima_adpcm_state *state, int16_t sample)
{
	int32_t step = ima_step_table[state->index];
	int32_t difference = (int32_t)sample - state->predictor;
	uint8_t code = 0;
	if (difference < 0) {
		code = 8U;
		difference = -difference;
	}
	int32_t delta = step >> 3;
	if (difference >= step) { code |= 4U; difference -= step; delta += step; }
	step >>= 1;
	if (difference >= step) { code |= 2U; difference -= step; delta += step; }
	step >>= 1;
	if (difference >= step) { code |= 1U; delta += step; }
	state->predictor += (code & 8U) != 0U ? -delta : delta;
	state->predictor = CLAMP(state->predictor, INT16_MIN, INT16_MAX);
	state->index = CLAMP(state->index + ima_index_table[code], 0, 88);
	return code;
}

static size_t ima_adpcm_encode(struct ima_adpcm_state *state, const uint8_t *pcm,
			       size_t pcm_bytes, uint8_t *output)
{
	size_t samples = pcm_bytes / sizeof(int16_t);
	for (size_t i = 0; i < samples; i += 2U) {
		int16_t first, second = 0;
		memcpy(&first, &pcm[i * sizeof(int16_t)], sizeof(first));
		uint8_t packed = ima_adpcm_encode_sample(state, first);
		if (i + 1U < samples) {
			memcpy(&second, &pcm[(i + 1U) * sizeof(int16_t)], sizeof(second));
			packed |= ima_adpcm_encode_sample(state, second) << 4;
		}
		output[i / 2U] = packed;
	}
	return (samples + 1U) / 2U;
}

static size_t ima_adpcm_encode_three(struct ima_adpcm_state states[3],
				     const uint8_t *far_pcm, const uint8_t *raw_pcm,
				     const uint8_t *aec_pcm, uint8_t *output)
{
	int16_t downsampled[3][AECM_FRAME_SAMPLES / 2U];
	uint8_t encoded[3][AEC_DIAG_ADPCM_BLOCK_SIZE];
	const int16_t *inputs[3] = {
		(const int16_t *)far_pcm,
		(const int16_t *)raw_pcm,
		(const int16_t *)aec_pcm,
	};

	/* Keep AECM itself at 16 kHz; only its diagnostic copies are decimated
	 * to 8 kHz so all three tracks fit reliably through the phone PAN uplink.
	 */
	for (size_t track = 0; track < 3U; track++) {
		for (size_t i = 0; i < AECM_FRAME_SAMPLES / 2U; i++) {
			downsampled[track][i] = inputs[track][i * 2U];
		}
		(void)ima_adpcm_encode(&states[track], (const uint8_t *)downsampled[track],
			AEC_DIAG_PCM_BLOCK_SIZE, encoded[track]);
	}
	for (size_t i = 0; i < AEC_DIAG_ADPCM_BLOCK_SIZE; i++) {
		output[i * 3U] = encoded[0][i];
		output[i * 3U + 1U] = encoded[1][i];
		output[i * 3U + 2U] = encoded[2][i];
	}
	return AECM_BLOCK_WIRE_SIZE;
}

static size_t ima_adpcm_decode(struct ima_adpcm_state *state, const uint8_t *encoded,
			       size_t encoded_bytes, uint8_t *pcm)
{
	for (size_t i = 0; i < encoded_bytes; i++) {
		uint8_t packed = encoded[i];
		for (size_t nibble = 0; nibble < 2U; nibble++) {
			uint8_t code = nibble == 0U ? packed & 0x0fU : packed >> 4;
			int32_t step = ima_step_table[state->index];
			int32_t delta = step >> 3;
			if ((code & 4U) != 0U) { delta += step; }
			if ((code & 2U) != 0U) { delta += step >> 1; }
			if ((code & 1U) != 0U) { delta += step >> 2; }
			state->predictor += (code & 8U) != 0U ? -delta : delta;
			state->predictor = CLAMP(state->predictor, INT16_MIN, INT16_MAX);
			state->index = CLAMP(state->index + ima_index_table[code], 0, 88);
			int16_t sample = (int16_t)state->predictor;
			memcpy(&pcm[(i * 2U + nibble) * sizeof(sample)], &sample, sizeof(sample));
		}
	}
	return encoded_bytes * 4U;
}

static bool put_key(zcbor_state_t *zse, const char *s)
{
	return zcbor_tstr_put_term(zse, s, strlen(s) + 1U);
}

static bool put_text(zcbor_state_t *zse, const char *s)
{
	return zcbor_tstr_put_term(zse, s, strlen(s) + 1U);
}

static uint32_t integer_sqrt(uint64_t value)
{
	uint64_t out = 0;
	uint64_t bit = (uint64_t)1 << 62;
	while (bit > value) { bit >>= 2; }
	while (bit != 0) {
		if (value >= out + bit) {
			value -= out + bit;
			out = (out >> 1) + bit;
		} else {
			out >>= 1;
		}
		bit >>= 2;
	}
	return (uint32_t)out;
}

static int send_all_locked(const uint8_t *data, size_t length)
{
	size_t sent = 0;
	while (sent < length) {
		int rc = zsock_send(client_fd, data + sent, length - sent, 0);
		if (rc <= 0) { return rc < 0 ? -errno : -ECONNRESET; }
		sent += (size_t)rc;
	}
	return 0;
}

static int send_cbor(const uint8_t *payload, size_t length)
{
	uint32_t be_length = sys_cpu_to_be32((uint32_t)length);
	int rc;
	if (length > CBOR_MAX) { return -EMSGSIZE; }
	k_mutex_lock(&socket_lock, K_FOREVER);
	if (client_fd < 0) {
		rc = -ENOTCONN;
	} else {
		memcpy(wire_frame, &be_length, sizeof(be_length));
		memcpy(&wire_frame[sizeof(be_length)], payload, length);
		rc = send_all_locked(wire_frame, sizeof(be_length) + length);
	}
	k_mutex_unlock(&socket_lock);
	return rc;
}

static int send_hello(void)
{
	uint8_t payload[256];
	ZCBOR_STATE_E(zse, 0, payload, sizeof(payload), 0);
	bool ok = zcbor_map_start_encode(zse, 5) &&
		put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
		put_key(zse, "op") && put_text(zse, "device.hello") &&
		put_key(zse, "device_id") && put_text(zse, "sf32-watch") &&
		put_key(zse, "token") && put_text(zse, CONFIG_MIC_PAN_DEVICE_TOKEN) &&
		put_key(zse, "aecm_ready") && zcbor_bool_put(zse, aecm_self_test_ok) &&
		zcbor_map_end_encode(zse, 5);

	return ok ? send_cbor(payload, zse->payload_mut - payload) : -EMSGSIZE;
}

static int send_item(const struct tx_item *item)
{
	static uint8_t payload[CBOR_MAX];
	ZCBOR_STATE_E(zse, 0, payload, sizeof(payload), 0);
	bool ok;

	if (item->kind == TX_ACK) {
		ok = zcbor_map_start_encode(zse, 4) &&
			put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
			put_key(zse, "id") && zcbor_uint32_put(zse, item->id) &&
			put_key(zse, "op") && put_text(zse, "mic.ack") &&
			put_key(zse, "rc") && zcbor_int32_put(zse, item->rc) &&
			zcbor_map_end_encode(zse, 4);
	} else if (item->kind == TX_DATA) {
		ok = zcbor_map_start_encode(zse, 7) &&
			put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
			put_key(zse, "id") && zcbor_uint32_put(zse, item->id) &&
			put_key(zse, "op") && put_text(zse, "mic.data") &&
			put_key(zse, "encoding") &&
			put_text(zse, result.aec ? "ima_adpcm_3ch" : "ima_adpcm") &&
			put_key(zse, "seq") && zcbor_uint32_put(zse, item->seq) &&
			put_key(zse, "offset") && zcbor_uint32_put(zse, item->offset) &&
			put_key(zse, "data") &&
			zcbor_bstr_encode_ptr(zse, (const char *)item->data, item->length) &&
			zcbor_map_end_encode(zse, 7);
	} else {
		ok = zcbor_map_start_encode(zse, 19) &&
			put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
			put_key(zse, "id") && zcbor_uint32_put(zse, result.id) &&
			put_key(zse, "op") && put_text(zse, "mic.end") &&
			put_key(zse, "samples") &&
			zcbor_uint32_put(zse, result.aec ? result.bytes / 4U : result.bytes / 2U) &&
			put_key(zse, "bytes") &&
			zcbor_uint32_put(zse, result.aec ? result.bytes / 2U : result.bytes) &&
			put_key(zse, "wire_bytes") && zcbor_uint32_put(zse, result.wire_bytes) &&
			put_key(zse, "encoding") &&
			put_text(zse, result.aec ? "ima_adpcm_3ch" : "ima_adpcm") &&
			put_key(zse, "dropped_blocks") && zcbor_uint32_put(zse, result.dropped_blocks) &&
			put_key(zse, "tx_dropped_blocks") && zcbor_uint32_put(zse, result.tx_dropped_blocks) &&
			put_key(zse, "peak") && zcbor_uint32_put(zse, result.peak) &&
			put_key(zse, "rms") && zcbor_uint32_put(zse, result.rms) &&
			put_key(zse, "clip_count") && zcbor_uint32_put(zse, result.clip_count) &&
			put_key(zse, "crc32") && zcbor_uint32_put(zse, result.crc32) &&
			put_key(zse, "timed_out") && zcbor_bool_put(zse, result.timed_out) &&
			put_key(zse, "aec_frames") && zcbor_uint32_put(zse, result.aec_frames) &&
			put_key(zse, "aec_process_us_total") &&
			zcbor_uint32_put(zse, result.aec_process_us_total) &&
			put_key(zse, "aec_process_us_max") &&
			zcbor_uint32_put(zse, result.aec_process_us_max) &&
			put_key(zse, "aec_far_misses") &&
			zcbor_uint32_put(zse, result.aec_far_misses) &&
			put_key(zse, "aec_errors") && zcbor_uint32_put(zse, result.aec_errors) &&
			zcbor_map_end_encode(zse, 19);
	}
	return ok ? send_cbor(payload, zse->payload_mut - payload) : -EMSGSIZE;
}

static void rx_done(const struct device *dev, uint8_t *buffer, uint32_t length, void *user_data)
{
	struct pcm_block *block;
	ARG_UNUSED(dev); ARG_UNUSED(user_data);
	if (!atomic_get(&capture_requested)) { return; }
	/* The codec DMA writes through to RAM while the CPU reads through D-cache. */
	(void)sys_cache_data_invd_range(buffer, length);
	if (length > PCM_BLOCK_SIZE ||
	    k_mem_slab_alloc(&pcm_slab, (void **)&block, K_NO_WAIT) != 0) {
		result.dropped_blocks++;
		return;
	}
	block->length = length;
	memcpy(block->data, buffer, length);
	k_fifo_put(&pcm_fifo, block);
}

static void drain_pcm(void)
{
	struct pcm_block *block;
	while ((block = k_fifo_get(&pcm_fifo, K_NO_WAIT)) != NULL) {
		k_mem_slab_free(&pcm_slab, block);
	}
}

static void aec_far_put(const uint8_t *pcm)
{
	uint8_t discarded[PCM_BLOCK_SIZE];

	if (!atomic_get(&aec_capture_active)) { return; }
	if (k_msgq_put(&aec_far_queue, pcm, K_NO_WAIT) == 0) { return; }
	/* Keep the freshest DAC reference if AEC processing temporarily lags. */
	(void)k_msgq_get(&aec_far_queue, discarded, K_NO_WAIT);
	(void)k_msgq_put(&aec_far_queue, pcm, K_NO_WAIT);
	atomic_inc(&aec_far_drops);
}

static void playback_tx_done(const struct device *dev, void *user_data)
{
	uint32_t available;
	uint32_t copied = 0;

	ARG_UNUSED(user_data);
	playback_callbacks++;
	available = ring_buf_size_get(&playback_ring);
	if (!playback_primed &&
	    (available >= PLAYBACK_START_THRESHOLD || atomic_get(&playback_input_ended))) {
		playback_primed = true;
	}
	if (!playback_primed) {
		memset(playback_dma_block, 0, sizeof(playback_dma_block));
		aec_far_put(playback_dma_block);
		playback_error = audio_codec_write(dev, playback_dma_block,
						 sizeof(playback_dma_block));
		if (playback_error < 0) { k_sem_give(&playback_done); }
		return;
	}
	copied = ring_buf_get(&playback_ring, playback_dma_block,
			      sizeof(playback_dma_block));
	if (copied < sizeof(playback_dma_block)) {
		memset(&playback_dma_block[copied], 0, sizeof(playback_dma_block) - copied);
		if (!atomic_get(&playback_input_ended)) {
			playback_primed = false;
			playback_underruns++;
		} else if (++playback_drain_blocks >= 2U) {
			k_sem_give(&playback_done);
		}
	}
	aec_far_put(playback_dma_block);
	playback_error = audio_codec_write(dev, playback_dma_block,
					 sizeof(playback_dma_block));
	if (playback_error < 0) {
		k_sem_give(&playback_done);
	}
}

static void playback_stop(void)
{
	if (atomic_cas(&playback_running, 1, 0)) {
		if (!atomic_get(&aec_capture_active)) {
			(void)audio_codec_stop(codec, AUDIO_DAI_DIR_TX);
			(void)audio_codec_register_done_callback(codec, NULL, NULL, NULL, NULL);
			codec_prepared = false;
		}
	}
	playback_primed = false;
	ring_buf_reset(&playback_ring);
}

static int playback_start(uint32_t id, uint32_t total_bytes, uint32_t total_wire_bytes,
			  enum speaker_encoding encoding)
{
	struct audio_codec_cfg cfg = {
		.dai_type = AUDIO_DAI_TYPE_PCM,
		.dai_cfg.pcm.dir = AUDIO_DAI_DIR_TX,
		.dai_cfg.pcm.pcm_width = AUDIO_PCM_WIDTH_16_BITS,
		.dai_cfg.pcm.channels = 1,
		.dai_cfg.pcm.block_size = PCM_BLOCK_SIZE,
		.dai_cfg.pcm.samplerate = AUDIO_PCM_RATE_16K,
		.dai_route = AUDIO_ROUTE_PLAYBACK,
	};
	audio_property_value_t volume = { .vol = PLAYBACK_VOLUME_DB };
	int rc;

	if ((total_bytes & 1U) != 0U || total_bytes == 0U || total_wire_bytes == 0U ||
	    (encoding == SPEAKER_ENCODING_ADPCM &&
	     total_bytes != total_wire_bytes * 4U)) {
		return -EINVAL;
	}
	if (encoding == SPEAKER_ENCODING_OPUS &&
	    (total_bytes % (OPUS_FRAME_SAMPLES * sizeof(int16_t))) != 0U) {
		return -EINVAL;
	}
	if ((atomic_get(&recording_state) && !atomic_get(&aec_capture_active)) ||
	    !atomic_cas(&playback_running, 0, 1)) {
		return -EBUSY;
	}
	playback_id = id;
	playback_total_bytes = total_bytes;
	playback_received_bytes = 0;
	playback_total_wire_bytes = total_wire_bytes;
	playback_received_wire_bytes = 0;
	playback_next_seq = 0;
	playback_crc32 = 0;
	playback_underruns = 0;
	playback_overflows = 0;
	playback_callbacks = 0;
	playback_started_at_ms = k_uptime_get_32();
	playback_buffer_waits = 0;
	playback_drain_blocks = 0;
	playback_primed = false;
	playback_error = 0;
	atomic_clear(&aec_speaker_end_pending);
	playback_encoding = encoding;
	playback_adpcm = (struct ima_adpcm_state){ 0 };
	playback_opus_decoder = NULL;
	if (encoding == SPEAKER_ENCODING_OPUS) {
		int decoder_size = opus_decoder_get_size(1);
		if (decoder_size <= 0 || decoder_size > sizeof(playback_opus_state)) {
			playback_stop();
			return -ENOMEM;
		}
		playback_opus_decoder = (OpusDecoder *)playback_opus_state;
		rc = opus_decoder_init(playback_opus_decoder, SAMPLE_RATE_HZ, 1);
		if (rc != OPUS_OK) {
			playback_stop();
			return -EINVAL;
		}
	}
	atomic_clear(&playback_input_ended);
	k_sem_reset(&playback_done);
	ring_buf_reset(&playback_ring);

	rc = device_is_ready(codec) ? 0 : device_init(codec);
	if (rc == 0) { rc = audio_codec_configure(codec, &cfg); }
	if (rc == 0) {
		rc = audio_codec_register_done_callback(codec, playback_tx_done,
						NULL,
						atomic_get(&aec_capture_active) ? rx_done : NULL,
						NULL);
	}
	if (rc == 0) {
		rc = audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME,
					      AUDIO_CHANNEL_ALL, volume);
	}
	if (rc == 0) {
		memset(playback_dma_block, 0, sizeof(playback_dma_block));
		aec_far_put(playback_dma_block);
		rc = audio_codec_write(codec, playback_dma_block, sizeof(playback_dma_block));
	}
	if (rc == 0) {
		rc = audio_codec_start(codec, atomic_get(&aec_capture_active) ?
			AUDIO_DAI_DIR_TX | AUDIO_DAI_DIR_RX : AUDIO_DAI_DIR_TX);
	}
	if (rc != 0) {
		playback_stop();
		return rc;
	}
	LOG_INF("speaker stream started: id=%u encoding=%s bytes=%u volume=%d dB",
		id, encoding == SPEAKER_ENCODING_OPUS ? "opus" : "ima_adpcm",
		total_bytes, PLAYBACK_VOLUME_DB);
	return 0;
}

static int prepare_codec(void)
{
	struct audio_codec_cfg cfg = {
		.dai_type = AUDIO_DAI_TYPE_PCM,
		.dai_cfg.pcm.dir = AUDIO_DAI_DIR_RX,
		.dai_cfg.pcm.pcm_width = AUDIO_PCM_WIDTH_16_BITS,
		.dai_cfg.pcm.channels = 1,
		.dai_cfg.pcm.block_size = PCM_BLOCK_SIZE,
		.dai_cfg.pcm.samplerate = AUDIO_PCM_RATE_16K,
		.dai_route = AUDIO_ROUTE_CAPTURE,
	};
	int rc;
	if (codec_prepared) { return 0; }
	rc = device_is_ready(codec) ? 0 : device_init(codec);
	if (rc == 0) { rc = audio_codec_configure(codec, &cfg); }
	if (rc == 0) {
		uintptr_t reg = DT_REG_ADDR(DT_ALIAS(codec0));
		uint32_t value = sys_read32(reg + offsetof(AUDCODEC_TypeDef, ADC_CH0_CFG));
		value &= ~(AUDCODEC_ADC_CH0_CFG_ROUGH_VOL_Msk |
			   AUDCODEC_ADC_CH0_CFG_FINE_VOL_Msk);
		value |= FIELD_PREP(AUDCODEC_ADC_CH0_CFG_ROUGH_VOL_Msk, ADC_ROUGH_VOL) |
			 FIELD_PREP(AUDCODEC_ADC_CH0_CFG_FINE_VOL_Msk, ADC_FINE_VOL);
		sys_write32(value, reg + offsetof(AUDCODEC_TypeDef, ADC_CH0_CFG));
		LOG_INF("ADC capture gain set to %+d dB", ADC_GAIN_DB);
	}
	if (rc == 0) { rc = audio_codec_register_done_callback(codec, NULL, NULL, rx_done, NULL); }
	codec_prepared = rc == 0;
	return rc;
}

static void queue_ack(uint32_t id, int rc)
{
	struct tx_item item = { .kind = TX_ACK, .id = id, .rc = rc };
	(void)k_msgq_put(&tx_queue, &item, K_NO_WAIT);
}

static void capture_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	for (;;) {
		struct command cmd;
		uint64_t squares = 0;
		uint32_t samples = 0, seq = 0;
		uint32_t target;
		int64_t deadline;
		int rc;
		struct tx_item stream_item = { .kind = TX_DATA };
		struct ima_adpcm_state adpcm = { 0 };
		struct ima_adpcm_state aec_adpcm[3] = { 0 };
		void *aecm = NULL;
		AecmConfig aecm_config = { .cngMode = 1, .echoMode = 3 };
		uint8_t far_pcm[PCM_BLOCK_SIZE] = { 0 };
		uint8_t aec_pcm[PCM_BLOCK_SIZE];

		k_msgq_get(&command_queue, &cmd, K_FOREVER);
		memset(&result, 0, sizeof(result));
		result.id = cmd.id;
		/* Capture is always encoded and queued incrementally.  The legacy
		 * stream flag remains in the wire command for protocol compatibility.
		 */
		result.stream = true;
		result.aec = cmd.aec;
		target = SAMPLE_RATE_HZ * 2U * cmd.duration_ms / 1000U;
		if (cmd.button_trigger) {
			LOG_INF("recording armed; press KEY1 to start");
			rc = k_sem_take(&record_button_sem, K_SECONDS(30));
			if (rc != 0 || !atomic_get(&capture_requested)) {
				atomic_clear(&capture_requested);
				atomic_clear(&recording_state);
				queue_ack(cmd.id, rc != 0 ? -ETIMEDOUT : -ECANCELED);
				continue;
			}
			/* Keep the button click and handling noise out of the recording. */
			k_sleep(K_MSEC(500));
		}
		deadline = k_uptime_get() + cmd.duration_ms + 500U;
		rc = 0;
		if (cmd.aec) {
			if (!aecm_self_test_ok) {
				rc = -ENOTSUP;
			} else {
				aecm = WebRtcAecm_Create();
				if (aecm == NULL) { rc = -ENOMEM; }
			}
			if (rc == 0 && WebRtcAecm_Init(aecm, SAMPLE_RATE_HZ) != 0) {
				rc = -EIO;
			}
			if (rc == 0 && WebRtcAecm_set_config(aecm, aecm_config) != 0) {
				rc = -EIO;
			}
			if (rc == 0) {
				k_msgq_purge(&aec_far_queue);
				atomic_clear(&aec_far_drops);
				atomic_set(&aec_capture_active, 1);
			}
		}
		if (rc == 0) { rc = prepare_codec(); }
		/* In AEC mode playback_start() starts TX and RX together. Starting
		 * them separately makes the SF32 driver recalibrate the PLL while RX
		 * is live and can stall indefinitely waiting for lock.
		 */
		if (rc == 0 && !cmd.aec) { rc = audio_codec_start(codec, AUDIO_DAI_DIR_RX); }
		if (rc != 0) {
			atomic_clear(&aec_capture_active);
			if (aecm != NULL) { WebRtcAecm_Free(aecm); }
			codec_prepared = false;
			LOG_ERR("microphone start failed: %d", rc);
			atomic_clear(&capture_requested);
			atomic_clear(&recording_state);
			queue_ack(cmd.id, rc);
			continue;
		}
		queue_ack(cmd.id, 0);
		while (atomic_get(&capture_requested) && result.bytes < target &&
		       k_uptime_get() < deadline) {
			struct pcm_block *block = k_fifo_get(&pcm_fifo, K_MSEC(100));
			if (block == NULL) { continue; }
			uint32_t count = MIN(block->length, target - result.bytes);
			for (uint32_t i = 0; i + 1U < count; i += 2U) {
				int16_t sample;
				memcpy(&sample, &block->data[i], 2);
				uint32_t mag = sample == INT16_MIN ? 32768U :
					(uint32_t)(sample < 0 ? -sample : sample);
				result.peak = MAX(result.peak, mag);
				result.clip_count += mag >= 32760U;
				squares += (int32_t)sample * (int32_t)sample;
				samples++;
			}
			if (stream_item.length == 0U) {
				stream_item.id = cmd.id;
				stream_item.seq = seq++;
				stream_item.offset = cmd.aec ? result.bytes / 2U : result.bytes;
			}
			size_t encoded;
			if (cmd.aec) {
				uint32_t started = k_cycle_get_32();
				if (k_msgq_get(&aec_far_queue, far_pcm, K_NO_WAIT) != 0) {
					memset(far_pcm, 0, sizeof(far_pcm));
					result.aec_far_misses++;
				}
				int far_count = WebRtcAecm_BufferFarend(aecm,
					(const int16_t *)far_pcm, AECM_FRAME_SAMPLES);
				int process_rc = WebRtcAecm_Process(aecm,
					(const int16_t *)block->data, NULL, (int16_t *)aec_pcm,
					AECM_FRAME_SAMPLES, AECM_DELAY_MS);
				uint32_t elapsed_us = k_cyc_to_us_floor32(k_cycle_get_32() - started);
				result.aec_frames++;
				result.aec_process_us_total += elapsed_us;
				result.aec_process_us_max = MAX(result.aec_process_us_max, elapsed_us);
				if (far_count != AECM_FRAME_SAMPLES || process_rc != 0) {
					memcpy(aec_pcm, block->data, count);
					result.aec_errors++;
				}
				encoded = ima_adpcm_encode_three(aec_adpcm, far_pcm, block->data,
					aec_pcm, &stream_item.data[stream_item.length]);
			} else {
				encoded = ima_adpcm_encode(&adpcm, block->data, count,
					&stream_item.data[stream_item.length]);
			}
			result.crc32 = crc32_ieee_update(result.crc32,
				&stream_item.data[stream_item.length], encoded);
			stream_item.length += encoded;
			result.wire_bytes += encoded;
			uint32_t chunk_size = cmd.aec ? AECM_CHUNK_SIZE : ADPCM_CHUNK_SIZE;
			uint32_t encoded_block_size = cmd.aec ? AECM_BLOCK_WIRE_SIZE :
				ADPCM_BLOCK_SIZE;
			if (stream_item.length == chunk_size) {
				if (k_msgq_put(&tx_queue, &stream_item, K_NO_WAIT) != 0) {
					result.tx_dropped_blocks += chunk_size / encoded_block_size;
				}
				stream_item.length = 0U;
			}
			result.bytes += count;
			k_mem_slab_free(&pcm_slab, block);
		}
		result.timed_out = atomic_get(&capture_requested) && result.bytes < target;
		atomic_clear(&capture_requested);
		if (cmd.aec) {
			atomic_clear(&aec_capture_active);
			result.aec_far_misses += (uint32_t)atomic_get(&aec_far_drops);
			(void)audio_codec_stop(codec, AUDIO_DAI_DIR_RX | AUDIO_DAI_DIR_TX);
			(void)audio_codec_register_done_callback(codec, NULL, NULL, NULL, NULL);
			atomic_clear(&playback_running);
			if (atomic_cas(&aec_speaker_end_pending, 1, 0)) {
				int speaker_rc = playback_error;

				LOG_INF("AEC speaker stream finished: id=%u bytes=%u crc=%08x "
					"underruns=%u overflows=%u result=%d",
					playback_id, playback_received_bytes, playback_crc32,
					playback_underruns, playback_overflows, speaker_rc);
				(void)send_speaker_reply("speaker.end", playback_id, speaker_rc);
			}
			if (aecm != NULL) { WebRtcAecm_Free(aecm); }
		} else {
			(void)audio_codec_stop(codec, AUDIO_DAI_DIR_RX);
		}
		/* The SF32 codec driver does not reliably restart RX from its stopped
		 * state without a fresh configure sequence.
		 */
		codec_prepared = false;
		drain_pcm();
		if (stream_item.length > 0U) {
			if (k_msgq_put(&tx_queue, &stream_item, K_NO_WAIT) != 0) {
				result.tx_dropped_blocks +=
					(stream_item.length + (cmd.aec ? AECM_BLOCK_WIRE_SIZE :
					 ADPCM_BLOCK_SIZE) - 1U) /
					(cmd.aec ? AECM_BLOCK_WIRE_SIZE : ADPCM_BLOCK_SIZE);
			}
		}
		result.rms = samples == 0 ? 0 : integer_sqrt(squares / samples);
		struct tx_item end = { .kind = TX_END, .id = cmd.id };
		(void)k_msgq_put(&tx_queue, &end, K_FOREVER);
	}
}

static void tx_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	for (;;) {
		struct tx_item item;
		k_msgq_get(&tx_queue, &item, K_FOREVER);
		int rc = send_item(&item);
		if (rc != 0) {
			LOG_ERR("failed to send %s frame: %d",
				item.kind == TX_DATA ? "data" :
				item.kind == TX_ACK ? "ack" : "end", rc);
		}
		if (item.kind == TX_END) { atomic_clear(&recording_state); }
	}
}

static int recv_all(int fd, uint8_t *data, size_t length)
{
	size_t received = 0;
	while (received < length) {
		int rc = zsock_recv(fd, data + received, length - received, 0);
		if (rc <= 0) { return rc < 0 ? -errno : -ECONNRESET; }
		received += (size_t)rc;
	}
	return 0;
}

static bool decode_start(const uint8_t *payload, size_t length, struct command *cmd)
{
	uint32_t version;
	struct zcbor_string op;
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 9);
	bool ok = zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "v") && zcbor_uint32_decode(zsd, &version) &&
		zcbor_search_key_tstr_lit(zsd, "id") && zcbor_uint32_decode(zsd, &cmd->id) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, &op) &&
		zcbor_search_key_tstr_lit(zsd, "duration_ms") &&
		zcbor_uint32_decode(zsd, &cmd->duration_ms) &&
		zcbor_search_key_tstr_lit(zsd, "stream") && zcbor_bool_decode(zsd, &cmd->stream) &&
		zcbor_search_key_tstr_lit(zsd, "button_trigger") &&
		zcbor_bool_decode(zsd, &cmd->button_trigger) &&
		zcbor_search_key_tstr_lit(zsd, "aec") && zcbor_bool_decode(zsd, &cmd->aec) &&
		zcbor_unordered_map_end_decode(zsd);
	return ok && version == 1 && op.len == 9 && memcmp(op.value, "mic.start", 9) == 0;
}

static bool decode_operation(const uint8_t *payload, size_t length, struct zcbor_string *op)
{
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 4);
	return zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, op);
}

static bool operation_is(const struct zcbor_string *op, const char *expected)
{
	return op->len == strlen(expected) && memcmp(op->value, expected, op->len) == 0;
}

static bool decode_speaker_start(const uint8_t *payload, size_t length, uint32_t *id,
				 uint32_t *total_bytes, uint32_t *total_wire_bytes,
				 enum speaker_encoding *speaker_encoding)
{
	uint32_t version, sample_rate, channels, sample_width;
	struct zcbor_string op, encoding;
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 10);
	bool ok = zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "v") && zcbor_uint32_decode(zsd, &version) &&
		zcbor_search_key_tstr_lit(zsd, "id") && zcbor_uint32_decode(zsd, id) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, &op) &&
		zcbor_search_key_tstr_lit(zsd, "encoding") &&
		zcbor_tstr_decode(zsd, &encoding) &&
		zcbor_search_key_tstr_lit(zsd, "sample_rate_hz") &&
		zcbor_uint32_decode(zsd, &sample_rate) &&
		zcbor_search_key_tstr_lit(zsd, "channels") &&
		zcbor_uint32_decode(zsd, &channels) &&
		zcbor_search_key_tstr_lit(zsd, "sample_width_bytes") &&
		zcbor_uint32_decode(zsd, &sample_width) &&
		zcbor_search_key_tstr_lit(zsd, "bytes") &&
		zcbor_uint32_decode(zsd, total_bytes) &&
		zcbor_search_key_tstr_lit(zsd, "wire_bytes") &&
		zcbor_uint32_decode(zsd, total_wire_bytes) &&
		zcbor_unordered_map_end_decode(zsd);
	if (!ok || version != 1 || !operation_is(&op, "speaker.start") ||
	    sample_rate != SAMPLE_RATE_HZ || channels != 1U || sample_width != 2U) {
		return false;
	}
	if (operation_is(&encoding, "ima_adpcm")) {
		*speaker_encoding = SPEAKER_ENCODING_ADPCM;
		return true;
	}
	if (operation_is(&encoding, "opus")) {
		*speaker_encoding = SPEAKER_ENCODING_OPUS;
		return true;
	}
	return false;
}

static bool decode_speaker_data(const uint8_t *payload, size_t length, uint32_t *id,
				uint32_t *seq, uint32_t *offset,
				struct zcbor_string *data)
{
	uint32_t version;
	struct zcbor_string op;
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 8);
	bool ok = zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "v") && zcbor_uint32_decode(zsd, &version) &&
		zcbor_search_key_tstr_lit(zsd, "id") && zcbor_uint32_decode(zsd, id) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, &op) &&
		zcbor_search_key_tstr_lit(zsd, "seq") && zcbor_uint32_decode(zsd, seq) &&
		zcbor_search_key_tstr_lit(zsd, "offset") &&
		zcbor_uint32_decode(zsd, offset) &&
		zcbor_search_key_tstr_lit(zsd, "data") && zcbor_bstr_decode(zsd, data) &&
		zcbor_unordered_map_end_decode(zsd);
	return ok && version == 1 && operation_is(&op, "speaker.data");
}

static bool decode_speaker_end(const uint8_t *payload, size_t length, uint32_t *id,
			       uint32_t *total_bytes, uint32_t *total_wire_bytes,
			       uint32_t *crc32)
{
	uint32_t version;
	struct zcbor_string op;
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 7);
	bool ok = zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "v") && zcbor_uint32_decode(zsd, &version) &&
		zcbor_search_key_tstr_lit(zsd, "id") && zcbor_uint32_decode(zsd, id) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, &op) &&
		zcbor_search_key_tstr_lit(zsd, "bytes") &&
		zcbor_uint32_decode(zsd, total_bytes) &&
		zcbor_search_key_tstr_lit(zsd, "wire_bytes") &&
		zcbor_uint32_decode(zsd, total_wire_bytes) &&
		zcbor_search_key_tstr_lit(zsd, "crc32") && zcbor_uint32_decode(zsd, crc32) &&
		zcbor_unordered_map_end_decode(zsd);
	return ok && version == 1 && operation_is(&op, "speaker.end");
}

static int send_speaker_reply(const char *op, uint32_t id, int rc)
{
	uint8_t payload[256];
	ZCBOR_STATE_E(zse, 0, payload, sizeof(payload), 0);
	bool final = strcmp(op, "speaker.end") == 0;
	bool ok = zcbor_map_start_encode(zse, final ? 13 : 4) &&
		put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
		put_key(zse, "id") && zcbor_uint32_put(zse, id) &&
		put_key(zse, "op") && put_text(zse, op) &&
		put_key(zse, "rc") && zcbor_int32_put(zse, rc);
	if (final) {
		ok = ok &&
			put_key(zse, "bytes") && zcbor_uint32_put(zse, playback_received_bytes) &&
			put_key(zse, "wire_bytes") &&
			zcbor_uint32_put(zse, playback_received_wire_bytes) &&
			put_key(zse, "crc32") && zcbor_uint32_put(zse, playback_crc32) &&
			put_key(zse, "underruns") && zcbor_uint32_put(zse, playback_underruns) &&
			put_key(zse, "overflows") && zcbor_uint32_put(zse, playback_overflows) &&
			put_key(zse, "buffered_bytes") &&
			zcbor_uint32_put(zse, ring_buf_size_get(&playback_ring)) &&
			put_key(zse, "callbacks") && zcbor_uint32_put(zse, playback_callbacks) &&
			put_key(zse, "elapsed_ms") &&
			zcbor_uint32_put(zse, k_uptime_get_32() - playback_started_at_ms) &&
			put_key(zse, "buffer_waits") &&
			zcbor_uint32_put(zse, playback_buffer_waits);
	}
	ok = ok && zcbor_map_end_encode(zse, final ? 13 : 4);
	return ok ? send_cbor(payload, zse->payload_mut - payload) : -EMSGSIZE;
}

static int handle_speaker_data(const uint8_t *payload, size_t length)
{
	struct zcbor_string data;
	uint32_t id, seq, offset;
	uint32_t written;
	size_t decoded_bytes;

	if (!decode_speaker_data(payload, length, &id, &seq, &offset, &data)) {
		return -EBADMSG;
	}
	if (!atomic_get(&playback_running) || id != playback_id) { return -ENOENT; }
	if (seq != playback_next_seq || offset != playback_received_wire_bytes ||
	    data.len == 0U || data.len > TX_DATA_SIZE ||
	    playback_received_wire_bytes + data.len > playback_total_wire_bytes) {
		playback_error = -EBADMSG;
		return playback_error;
	}
	if (playback_encoding == SPEAKER_ENCODING_OPUS) {
		int samples = opus_decode(playback_opus_decoder, data.value, data.len,
					  (opus_int16 *)playback_decode_block,
					  OPUS_FRAME_SAMPLES, 0);
		if (samples != OPUS_FRAME_SAMPLES) {
			playback_error = samples < 0 ? -EBADMSG : -EMSGSIZE;
			return playback_error;
		}
		decoded_bytes = (size_t)samples * sizeof(int16_t);
	} else {
		decoded_bytes = ima_adpcm_decode(&playback_adpcm, data.value, data.len,
						 playback_decode_block);
	}
	int64_t buffer_deadline = k_uptime_get() + 1000;
	while (ring_buf_space_get(&playback_ring) < decoded_bytes) {
		playback_buffer_waits++;
		if (!atomic_get(&playback_running) || k_uptime_get() >= buffer_deadline) {
			playback_overflows++;
			playback_error = -ENOSPC;
			return playback_error;
		}
		k_sleep(K_MSEC(1));
	}
	written = ring_buf_put(&playback_ring, playback_decode_block, decoded_bytes);
	if (written != decoded_bytes) {
		playback_overflows++;
		playback_error = -ENOSPC;
		LOG_ERR("speaker overflow: callbacks=%u buffered=%u decoded=%u elapsed=%u ms",
			playback_callbacks, ring_buf_size_get(&playback_ring),
			(uint32_t)decoded_bytes, k_uptime_get_32() - playback_started_at_ms);
		return playback_error;
	}
	playback_crc32 = crc32_ieee_update(playback_crc32, data.value, data.len);
	playback_received_wire_bytes += data.len;
	playback_received_bytes += decoded_bytes;
	playback_next_seq++;
	return 0;
}

static int handle_speaker_end(const uint8_t *payload, size_t length)
{
	uint32_t id, total_bytes, total_wire_bytes, crc32;
	int rc;

	if (!decode_speaker_end(payload, length, &id, &total_bytes, &total_wire_bytes,
				&crc32)) {
		return -EBADMSG;
	}
	if (!atomic_get(&playback_running) || id != playback_id) { return -ENOENT; }
	rc = playback_error;
	if (rc == 0 && (total_bytes != playback_total_bytes ||
			playback_received_bytes != playback_total_bytes ||
			total_wire_bytes != playback_total_wire_bytes ||
			playback_received_wire_bytes != playback_total_wire_bytes ||
			crc32 != playback_crc32)) {
		rc = -EBADMSG;
	}
	atomic_set(&playback_input_ended, 1);
	if (atomic_get(&aec_capture_active)) {
		/* RX and TX share the codec clock in full-duplex mode.  Let the
		 * capture task stop both directions and report the final playback
		 * statistics instead of blocking this network receive loop.
		 */
		if (rc != 0) {
			playback_error = rc;
		}
		atomic_set(&aec_speaker_end_pending, 1);
		return 0;
	}
	if (k_sem_take(&playback_done, K_SECONDS(15)) != 0 && rc == 0) {
		rc = -ETIMEDOUT;
	}
	if (playback_error < 0 && rc == 0) { rc = playback_error; }
	LOG_INF("speaker stream finished: id=%u bytes=%u crc=%08x underruns=%u overflows=%u result=%d",
		id, playback_received_bytes, playback_crc32, playback_underruns,
		playback_overflows, rc);
	playback_stop();
	return send_speaker_reply("speaker.end", id, rc);
}

static void close_client(int fd)
{
	k_mutex_lock(&socket_lock, K_FOREVER);
	if (client_fd == fd) { client_fd = -1; }
	k_mutex_unlock(&socket_lock);
	zsock_close(fd);
}

static void net_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
	for (;;) {
		struct watch_network_status status;
		struct sockaddr_in peer = { .sin_family = AF_INET, .sin_port = htons(SERVER_PORT) };
		uint8_t payload[CBOR_MAX];
		char peer_addr[NET_IPV4_ADDR_LEN];
		uint32_t be_length;
		int fd;

		watch_network_get_status(&status);
		if (status.state != WATCH_NETWORK_ONLINE) { k_sleep(K_SECONDS(1)); continue; }
		if (zsock_inet_pton(AF_INET, CONFIG_MIC_PAN_SERVER_IPV4, &peer.sin_addr) != 1) {
			LOG_ERR("invalid backend IPv4 address: %s", CONFIG_MIC_PAN_SERVER_IPV4);
			return;
		}
		fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (fd < 0) { k_sleep(K_SECONDS(1)); continue; }
		if (zsock_connect(fd, (struct sockaddr *)&peer, sizeof(peer)) != 0) {
			zsock_close(fd); k_sleep(K_SECONDS(2)); continue;
		}
		int tcp_nodelay = 1;
		if (zsock_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &tcp_nodelay,
				       sizeof(tcp_nodelay)) != 0) {
			LOG_WRN("failed to enable TCP_NODELAY: %d", errno);
		}
		k_mutex_lock(&socket_lock, K_FOREVER); client_fd = fd; k_mutex_unlock(&socket_lock);
		if (send_hello() != 0) {
			close_client(fd);
			k_sleep(K_SECONDS(2));
			continue;
		}
		if (net_addr_ntop(AF_INET, &peer.sin_addr, peer_addr, sizeof(peer_addr)) == NULL) {
			strcpy(peer_addr, "?.?.?.?");
		}
		LOG_INF("connected to PAN backend %s:%d", peer_addr, SERVER_PORT);
		while (recv_all(fd, (uint8_t *)&be_length, 4) == 0) {
			uint32_t length = sys_be32_to_cpu(be_length);
			struct zcbor_string op;
			if (length == 0 || length > sizeof(payload) || recv_all(fd, payload, length) != 0) { break; }
			if (!decode_operation(payload, length, &op)) {
				queue_ack(0, -EBADMSG);
				continue;
			}
			if (operation_is(&op, "mic.start")) {
				struct command cmd;
				if (!decode_start(payload, length, &cmd)) {
					queue_ack(0, -EBADMSG);
					continue;
				}
				if (cmd.duration_ms == 0 || cmd.duration_ms > MAX_STREAM_DURATION_MS ||
				    (cmd.aec && (cmd.duration_ms % 10U) != 0U)) {
					queue_ack(cmd.id, -ERANGE);
				} else if (atomic_get(&playback_running) ||
					   !atomic_cas(&recording_state, 0, 1)) {
					queue_ack(cmd.id, -EBUSY);
				} else {
					atomic_set(&capture_requested, 1);
					(void)k_msgq_put(&command_queue, &cmd, K_FOREVER);
				}
			} else if (operation_is(&op, "speaker.start")) {
				uint32_t id = 0, total_bytes = 0, total_wire_bytes = 0;
				enum speaker_encoding encoding;
				int rc = decode_speaker_start(payload, length, &id, &total_bytes,
							      &total_wire_bytes, &encoding) ?
					playback_start(id, total_bytes, total_wire_bytes, encoding) :
					-EBADMSG;
				(void)send_speaker_reply("speaker.ack", id, rc);
			} else if (operation_is(&op, "speaker.data")) {
				int rc = handle_speaker_data(payload, length);
				if (rc != 0) { LOG_ERR("speaker data rejected: %d", rc); }
			} else if (operation_is(&op, "speaker.end")) {
				int rc = handle_speaker_end(payload, length);
				if (rc != 0) { LOG_ERR("speaker end failed: %d", rc); }
			} else {
				LOG_WRN("unsupported backend operation: %.*s", op.len, op.value);
			}
		}
		close_client(fd);
		atomic_clear(&capture_requested);
		playback_stop();
		LOG_WRN("PAN backend disconnected");
	}
}

static void record_button_pressed(const struct device *port, struct gpio_callback *cb,
				  gpio_port_pins_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	k_sem_give(&record_button_sem);
}

static int init_record_button(void)
{
	int rc;

	if (!gpio_is_ready_dt(&record_button)) { return -ENODEV; }
	rc = gpio_pin_configure_dt(&record_button, GPIO_INPUT);
	if (rc != 0) { return rc; }
	gpio_init_callback(&record_button_cb, record_button_pressed, BIT(record_button.pin));
	rc = gpio_add_callback(record_button.port, &record_button_cb);
	if (rc != 0) { return rc; }
	return gpio_pin_interrupt_configure_dt(&record_button, GPIO_INT_EDGE_TO_ACTIVE);
}

int main(void)
{
	codec = DEVICE_DT_GET(DT_ALIAS(codec0));
	ring_buf_init(&playback_ring, sizeof(playback_ring_data), playback_ring_data);
	aecm_self_test_ok = aecm_self_test();
	LOG_INF("WebRTC AECM self-test: %s", aecm_self_test_ok ? "ready" : "failed");
	int rc = watch_network_init();
	if (rc != 0) { LOG_ERR("PAN init failed: %d", rc); return 0; }
	rc = init_record_button();
	if (rc != 0) { LOG_ERR("KEY1 init failed: %d", rc); return 0; }
	k_thread_create(&tx_thread, mic_pan_tx_stack, K_THREAD_STACK_SIZEOF(mic_pan_tx_stack), tx_entry,
		NULL, NULL, NULL, 5, 0, K_NO_WAIT);
	k_thread_create(&capture_thread, mic_pan_capture_stack, K_THREAD_STACK_SIZEOF(mic_pan_capture_stack), capture_entry,
		NULL, NULL, NULL, 4, 0, K_NO_WAIT);
	k_thread_create(&net_thread, mic_pan_net_stack, K_THREAD_STACK_SIZEOF(mic_pan_net_stack), net_entry,
		NULL, NULL, NULL, 7, 0, K_NO_WAIT);
	LOG_INF("mic PAN diagnostic ready; backend TCP port %d", SERVER_PORT);
	return 0;
}
