/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zcbor_decode.h>
#include <zcbor_encode.h>
#include <zephyr/audio/codec.h>
#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/crc.h>

LOG_MODULE_REGISTER(mic_uart_cbor, LOG_LEVEL_INF);

#define SAMPLE_RATE_HZ          16000U
#define PCM_BLOCK_SIZE          320U
#define PCM_BLOCK_COUNT         64U
#define MAX_DURATION_MS         5000U
#define MAX_PCM_BYTES           (SAMPLE_RATE_HZ * 2U * MAX_DURATION_MS / 1000U)
#define UART_RX_ENCODED_MAX     256U
#define UART_RX_CBOR_MAX        256U
#define UART_TX_CBOR_MAX        448U
#define UART_TX_ENCODED_MAX     456U
#define TX_QUEUE_DEPTH          32U
#define PROTOCOL_VERSION        1U

enum recorder_state {
	REC_IDLE,
	REC_RECORDING,
	REC_UPLOADING,
};

enum tx_kind {
	TX_ACK,
	TX_DATA,
	TX_END,
	TX_ERROR,
};

struct pcm_block {
	void *fifo_reserved;
	uint32_t length;
	uint8_t data[PCM_BLOCK_SIZE];
};

struct rx_frame {
	uint16_t length;
	uint8_t data[UART_RX_CBOR_MAX];
};

struct tx_item {
	enum tx_kind kind;
	uint32_t id;
	uint32_t seq;
	uint32_t offset;
	uint32_t length;
	int32_t rc;
	uint8_t data[PCM_BLOCK_SIZE];
};

struct capture_result {
	uint32_t id;
	uint32_t bytes;
	uint32_t dropped_blocks;
	uint32_t tx_dropped_blocks;
	uint32_t peak;
	uint32_t rms;
	uint32_t clip_count;
	uint32_t crc32;
	bool stream;
	bool timed_out;
};

K_MEM_SLAB_DEFINE(pcm_slab, sizeof(struct pcm_block), PCM_BLOCK_COUNT, 4);
K_FIFO_DEFINE(pcm_fifo);
K_MSGQ_DEFINE(rx_queue, sizeof(struct rx_frame), 4, 4);
K_MSGQ_DEFINE(tx_queue, sizeof(struct tx_item), TX_QUEUE_DEPTH, 4);
K_SEM_DEFINE(capture_wake, 0, 1);
K_THREAD_STACK_DEFINE(protocol_stack, 3072);
K_THREAD_STACK_DEFINE(capture_stack, 3072);
K_THREAD_STACK_DEFINE(tx_stack, 3072);

static struct k_thread protocol_thread;
static struct k_thread capture_thread;
static struct k_thread tx_thread;
static const struct device *uart_dev;
static const struct device *codec_dev;
static uint8_t __aligned(4) recording[MAX_PCM_BYTES];
static atomic_t recorder_state = ATOMIC_INIT(REC_IDLE);
static atomic_t capture_requested;
static uint32_t capture_id;
static uint32_t capture_duration_ms;
static bool capture_stream;
static struct capture_result last_result;
static bool codec_prepared;

static uint8_t uart_rx_encoded[UART_RX_ENCODED_MAX];
static size_t uart_rx_encoded_len;

static bool str_eq(const struct zcbor_string *value, const char *literal)
{
	size_t length = strlen(literal);

	return value->len == length && memcmp(value->value, literal, length) == 0;
}

static size_t cobs_encode(const uint8_t *src, size_t length, uint8_t *dst, size_t capacity)
{
	size_t read = 0;
	size_t write = 1;
	size_t code_index = 0;
	uint8_t code = 1;

	if (capacity == 0) {
		return 0;
	}
	while (read < length) {
		if (src[read] == 0) {
			if (code_index >= capacity) {
				return 0;
			}
			dst[code_index] = code;
			code = 1;
			code_index = write++;
			if (write > capacity) {
				return 0;
			}
			read++;
		} else {
			if (write >= capacity) {
				return 0;
			}
			dst[write++] = src[read++];
			if (++code == 0xff) {
				dst[code_index] = code;
				code = 1;
				code_index = write++;
				if (write > capacity) {
					return 0;
				}
			}
		}
	}
	dst[code_index] = code;
	return write;
}

static size_t cobs_decode(const uint8_t *src, size_t length, uint8_t *dst, size_t capacity)
{
	size_t read = 0;
	size_t write = 0;

	while (read < length) {
		uint8_t code = src[read++];

		if (code == 0 || read + code - 1U > length) {
			return 0;
		}
		for (uint8_t i = 1; i < code; i++) {
			if (write >= capacity) {
				return 0;
			}
			dst[write++] = src[read++];
		}
		if (code != 0xff && read < length) {
			if (write >= capacity) {
				return 0;
			}
			dst[write++] = 0;
		}
	}
	return write;
}

static void uart_receive_byte(uint8_t byte)
{
	/* Minimal board bring-up probe: an idle '?' is answered before framing/CBOR. */
	if (byte == '?' && uart_rx_encoded_len == 0) {
		LOG_INF("protocol probe received on USART2");
		uart_poll_out(uart_dev, '!');
		return;
	}
	if (byte == 0) {
		if (uart_rx_encoded_len != 0) {
			struct rx_frame frame;
			size_t decoded = cobs_decode(uart_rx_encoded, uart_rx_encoded_len,
						     frame.data, sizeof(frame.data));

			if (decoded >= sizeof(uint32_t)) {
				uint32_t received_crc;
				uint32_t calculated_crc;

				memcpy(&received_crc, &frame.data[decoded - sizeof(uint32_t)],
				       sizeof(received_crc));
				calculated_crc = crc32_ieee(frame.data, decoded - sizeof(uint32_t));
				if (received_crc == calculated_crc) {
					frame.length = decoded - sizeof(uint32_t);
					(void)k_msgq_put(&rx_queue, &frame, K_NO_WAIT);
				}
			}
		}
		uart_rx_encoded_len = 0;
	} else if (uart_rx_encoded_len < sizeof(uart_rx_encoded)) {
		uart_rx_encoded[uart_rx_encoded_len++] = byte;
	} else {
		uart_rx_encoded_len = 0;
	}
}

static bool put_key(zcbor_state_t *zse, const char *key)
{
	return zcbor_tstr_put_term(zse, key, strlen(key) + 1U);
}

static bool put_text(zcbor_state_t *zse, const char *value)
{
	return zcbor_tstr_put_term(zse, value, strlen(value) + 1U);
}

static void uart_send_cbor(const uint8_t *cbor, size_t cbor_len)
{
	uint8_t raw[UART_TX_CBOR_MAX + sizeof(uint32_t)];
	uint8_t encoded[UART_TX_ENCODED_MAX];
	uint32_t crc;
	size_t encoded_len;

	if (cbor_len > UART_TX_CBOR_MAX) {
		return;
	}
	memcpy(raw, cbor, cbor_len);
	crc = crc32_ieee(cbor, cbor_len);
	memcpy(&raw[cbor_len], &crc, sizeof(crc));
	encoded_len = cobs_encode(raw, cbor_len + sizeof(crc), encoded, sizeof(encoded));
	if (encoded_len == 0) {
		return;
	}
	for (size_t i = 0; i < encoded_len; i++) {
		uart_poll_out(uart_dev, encoded[i]);
	}
	uart_poll_out(uart_dev, 0);
}

static void send_ack(const struct tx_item *item)
{
	uint8_t payload[160];
	ZCBOR_STATE_E(zse, 0, payload, sizeof(payload), 0);
	const char *state = atomic_get(&recorder_state) == REC_RECORDING ? "recording" :
		atomic_get(&recorder_state) == REC_UPLOADING ? "uploading" : "idle";
	bool ok = zcbor_map_start_encode(zse, 5) &&
		put_key(zse, "v") && zcbor_uint32_put(zse, PROTOCOL_VERSION) &&
		put_key(zse, "id") && zcbor_uint32_put(zse, item->id) &&
		put_key(zse, "op") && put_text(zse, "mic.ack") &&
		put_key(zse, "state") && put_text(zse, state) &&
		put_key(zse, "rc") && zcbor_int32_put(zse, item->rc) &&
		zcbor_map_end_encode(zse, 5);

	if (ok) {
		uart_send_cbor(payload, zse->payload_mut - payload);
	}
}

static void send_data(const struct tx_item *item)
{
	uint8_t payload[UART_TX_CBOR_MAX];
	ZCBOR_STATE_E(zse, 0, payload, sizeof(payload), 0);
	bool ok = zcbor_map_start_encode(zse, 6) &&
		put_key(zse, "v") && zcbor_uint32_put(zse, PROTOCOL_VERSION) &&
		put_key(zse, "id") && zcbor_uint32_put(zse, item->id) &&
		put_key(zse, "op") && put_text(zse, "mic.data") &&
		put_key(zse, "seq") && zcbor_uint32_put(zse, item->seq) &&
		put_key(zse, "offset") && zcbor_uint32_put(zse, item->offset) &&
		put_key(zse, "data") &&
		zcbor_bstr_encode_ptr(zse, (const char *)item->data, item->length) &&
		zcbor_map_end_encode(zse, 6);

	if (ok) {
		uart_send_cbor(payload, zse->payload_mut - payload);
	}
}

static void send_end(void)
{
	uint8_t payload[320];
	ZCBOR_STATE_E(zse, 0, payload, sizeof(payload), 0);
	bool ok = zcbor_map_start_encode(zse, 12) &&
		put_key(zse, "v") && zcbor_uint32_put(zse, PROTOCOL_VERSION) &&
		put_key(zse, "id") && zcbor_uint32_put(zse, last_result.id) &&
		put_key(zse, "op") && put_text(zse, "mic.end") &&
		put_key(zse, "samples") && zcbor_uint32_put(zse, last_result.bytes / 2U) &&
		put_key(zse, "bytes") && zcbor_uint32_put(zse, last_result.bytes) &&
		put_key(zse, "dropped_blocks") && zcbor_uint32_put(zse, last_result.dropped_blocks) &&
		put_key(zse, "tx_dropped_blocks") && zcbor_uint32_put(zse, last_result.tx_dropped_blocks) &&
		put_key(zse, "peak") && zcbor_uint32_put(zse, last_result.peak) &&
		put_key(zse, "rms") && zcbor_uint32_put(zse, last_result.rms) &&
		put_key(zse, "clip_count") && zcbor_uint32_put(zse, last_result.clip_count) &&
		put_key(zse, "crc32") && zcbor_uint32_put(zse, last_result.crc32) &&
		put_key(zse, "timed_out") && zcbor_bool_put(zse, last_result.timed_out) &&
		zcbor_map_end_encode(zse, 12);

	if (ok) {
		uart_send_cbor(payload, zse->payload_mut - payload);
	}
}

static void queue_simple(enum tx_kind kind, uint32_t id, int32_t rc)
{
	struct tx_item item = { .kind = kind, .id = id, .rc = rc };
	(void)k_msgq_put(&tx_queue, &item, K_NO_WAIT);
}

static uint32_t integer_sqrt(uint64_t value)
{
	uint64_t result = 0;
	uint64_t bit = (uint64_t)1 << 62;

	while (bit > value) {
		bit >>= 2;
	}
	while (bit != 0) {
		if (value >= result + bit) {
			value -= result + bit;
			result = (result >> 1) + bit;
		} else {
			result >>= 1;
		}
		bit >>= 2;
	}
	return (uint32_t)result;
}

static void rx_done(const struct device *dev, uint8_t *buffer, uint32_t length, void *user_data)
{
	struct pcm_block *block;

	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);
	if (!atomic_get(&capture_requested)) {
		return;
	}
	(void)sys_cache_data_invd_range(buffer, length);
	if (length > PCM_BLOCK_SIZE ||
	    k_mem_slab_alloc(&pcm_slab, (void **)&block, K_NO_WAIT) != 0) {
		last_result.dropped_blocks++;
		return;
	}
	block->length = length;
	memcpy(block->data, buffer, length);
	k_fifo_put(&pcm_fifo, block);
}

static void drain_pcm_fifo(void)
{
	struct pcm_block *block;

	while ((block = k_fifo_get(&pcm_fifo, K_NO_WAIT)) != NULL) {
		k_mem_slab_free(&pcm_slab, block);
	}
}

static int prepare_codec(void)
{
	struct audio_codec_cfg config = {
		.dai_type = AUDIO_DAI_TYPE_PCM,
		.dai_cfg.pcm.dir = AUDIO_DAI_DIR_RX,
		.dai_cfg.pcm.pcm_width = AUDIO_PCM_WIDTH_16_BITS,
		.dai_cfg.pcm.channels = 1,
		.dai_cfg.pcm.block_size = PCM_BLOCK_SIZE,
		.dai_cfg.pcm.samplerate = AUDIO_PCM_RATE_16K,
		.dai_route = AUDIO_ROUTE_CAPTURE,
	};
	int err;

	if (codec_prepared) {
		return 0;
	}
	err = device_is_ready(codec_dev) ? 0 : device_init(codec_dev);
	if (err == 0) {
		err = audio_codec_configure(codec_dev, &config);
	}
	if (err == 0) {
		err = audio_codec_register_done_callback(codec_dev, NULL, NULL, rx_done, NULL);
	}
	codec_prepared = err == 0;
	if (err == 0) {
		LOG_INF("microphone codec ready: 16 kHz mono s16");
	} else {
		LOG_ERR("microphone codec setup failed: %d", err);
	}
	return err;
}

static void capture_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		uint64_t square_sum = 0;
		uint32_t sample_count = 0;
		uint32_t target_bytes;
		uint32_t seq = 0;
		int64_t capture_deadline;
		int err;

		k_sem_take(&capture_wake, K_FOREVER);
		memset(&last_result, 0, sizeof(last_result));
		last_result.id = capture_id;
		last_result.stream = capture_stream;
		target_bytes = SAMPLE_RATE_HZ * 2U * capture_duration_ms / 1000U;
		capture_deadline = k_uptime_get() + capture_duration_ms + 500U;
		drain_pcm_fifo();
		err = prepare_codec();
		if (err == 0) {
			err = audio_codec_start(codec_dev, AUDIO_DAI_DIR_RX);
		}
		if (err < 0) {
			atomic_clear(&capture_requested);
			atomic_set(&recorder_state, REC_IDLE);
			queue_simple(TX_ERROR, capture_id, err);
			continue;
		}

		while (atomic_get(&capture_requested) && last_result.bytes < target_bytes &&
		       k_uptime_get() < capture_deadline) {
			struct pcm_block *block = k_fifo_get(&pcm_fifo, K_MSEC(100));
			uint32_t copy_len;

			if (block == NULL) {
				continue;
			}
			copy_len = MIN(block->length, target_bytes - last_result.bytes);
			memcpy(&recording[last_result.bytes], block->data, copy_len);
			for (uint32_t i = 0; i + 1U < copy_len; i += 2U) {
				int16_t sample;
				uint32_t magnitude;

				memcpy(&sample, &block->data[i], sizeof(sample));
				magnitude = sample == INT16_MIN ? 32768U : (uint32_t)(sample < 0 ? -sample : sample);
				last_result.peak = MAX(last_result.peak, magnitude);
				last_result.clip_count += magnitude >= 32760U;
				square_sum += (int32_t)sample * (int32_t)sample;
				sample_count++;
			}
			if (capture_stream) {
				struct tx_item item = {
					.kind = TX_DATA,
					.id = capture_id,
					.seq = seq++,
					.offset = last_result.bytes,
					.length = copy_len,
				};

				memcpy(item.data, block->data, copy_len);
				if (k_msgq_put(&tx_queue, &item, K_NO_WAIT) != 0) {
					last_result.tx_dropped_blocks++;
				}
			}
			last_result.bytes += copy_len;
			k_mem_slab_free(&pcm_slab, block);
		}

		last_result.timed_out = atomic_get(&capture_requested) &&
			last_result.bytes < target_bytes;
		atomic_clear(&capture_requested);
		(void)audio_codec_stop(codec_dev, AUDIO_DAI_DIR_RX);
		drain_pcm_fifo();
		last_result.rms = sample_count == 0 ? 0 : integer_sqrt(square_sum / sample_count);
		last_result.crc32 = crc32_ieee(recording, last_result.bytes);
		atomic_set(&recorder_state, REC_UPLOADING);
		struct tx_item end_item = { .kind = TX_END, .id = capture_id };
		(void)k_msgq_put(&tx_queue, &end_item, K_FOREVER);
	}
}

static void tx_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		struct tx_item item;

		k_msgq_get(&tx_queue, &item, K_FOREVER);
		if (item.kind == TX_ACK || item.kind == TX_ERROR) {
			send_ack(&item);
		} else if (item.kind == TX_DATA) {
			send_data(&item);
		} else if (item.kind == TX_END) {
			if (!last_result.stream) {
				uint32_t seq = 0;

				for (uint32_t offset = 0; offset < last_result.bytes; offset += PCM_BLOCK_SIZE) {
					struct tx_item data = {
						.kind = TX_DATA,
						.id = last_result.id,
						.seq = seq++,
						.offset = offset,
						.length = MIN(PCM_BLOCK_SIZE, last_result.bytes - offset),
					};

					memcpy(data.data, &recording[offset], data.length);
					send_data(&data);
				}
			}
			send_end();
			atomic_set(&recorder_state, REC_IDLE);
		}
	}
}

static bool decode_command(const uint8_t *payload, size_t length, struct zcbor_string *op,
			   uint32_t *id, uint32_t *duration_ms, bool *stream)
{
	uint32_t version;
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 8);

	return zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "v") && zcbor_uint32_decode(zsd, &version) &&
		zcbor_search_key_tstr_lit(zsd, "id") && zcbor_uint32_decode(zsd, id) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, op) &&
		zcbor_search_key_tstr_lit(zsd, "duration_ms") && zcbor_uint32_decode(zsd, duration_ms) &&
		zcbor_search_key_tstr_lit(zsd, "stream") && zcbor_bool_decode(zsd, stream) &&
		zcbor_unordered_map_end_decode(zsd) && version == PROTOCOL_VERSION;
}

static void protocol_entry(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	int64_t next_heartbeat = k_uptime_get() + 5000;
	for (;;) {
		struct rx_frame frame;
		uint8_t byte;
		struct zcbor_string op;
		uint32_t id = 0;
		uint32_t duration_ms = 0;
		bool stream = false;

		while (uart_poll_in(uart_dev, &byte) == 0) {
			uart_receive_byte(byte);
		}
		if (k_uptime_get() >= next_heartbeat) {
			LOG_INF("alive: state=%ld", atomic_get(&recorder_state));
			next_heartbeat = k_uptime_get() + 5000;
		}
		if (k_msgq_get(&rx_queue, &frame, K_NO_WAIT) != 0) {
			k_yield();
			continue;
		}
		if (!decode_command(frame.data, frame.length, &op, &id, &duration_ms, &stream)) {
			queue_simple(TX_ERROR, id, -EBADMSG);
			continue;
		}
		if (str_eq(&op, "mic.start")) {
			if (duration_ms == 0 || duration_ms > MAX_DURATION_MS) {
				queue_simple(TX_ERROR, id, -ERANGE);
			} else if (!atomic_cas(&recorder_state, REC_IDLE, REC_RECORDING)) {
				queue_simple(TX_ERROR, id, -EBUSY);
			} else {
				capture_id = id;
				capture_duration_ms = duration_ms;
				capture_stream = stream;
				atomic_set(&capture_requested, 1);
				queue_simple(TX_ACK, id, 0);
				k_sem_give(&capture_wake);
			}
		} else if (str_eq(&op, "mic.stop")) {
			if (atomic_get(&recorder_state) != REC_RECORDING) {
				queue_simple(TX_ERROR, id, -EALREADY);
			} else {
				atomic_clear(&capture_requested);
				queue_simple(TX_ACK, id, 0);
			}
		} else if (str_eq(&op, "mic.status")) {
			queue_simple(TX_ACK, id, 0);
		} else {
			queue_simple(TX_ERROR, id, -ENOTSUP);
		}
	}
}

int main(void)
{
	uart_dev = DEVICE_DT_GET(DT_ALIAS(mic_uart));
	codec_dev = DEVICE_DT_GET(DT_ALIAS(codec0));
	if (!device_is_ready(uart_dev)) {
		LOG_ERR("USART2 protocol UART is not ready");
		return -ENODEV;
	}

	k_thread_create(&tx_thread, tx_stack, K_THREAD_STACK_SIZEOF(tx_stack), tx_entry,
			NULL, NULL, NULL, 4, 0, K_NO_WAIT);
	k_thread_name_set(&tx_thread, "mic_uart_tx");
	k_thread_create(&capture_thread, capture_stack, K_THREAD_STACK_SIZEOF(capture_stack),
			capture_entry, NULL, NULL, NULL, 3, 0, K_NO_WAIT);
	k_thread_name_set(&capture_thread, "mic_capture");
	k_thread_create(&protocol_thread, protocol_stack, K_THREAD_STACK_SIZEOF(protocol_stack),
			protocol_entry, NULL, NULL, NULL, 5, 0, K_NO_WAIT);
	k_thread_name_set(&protocol_thread, "mic_protocol");
	LOG_INF("ready: console=USART1 PA19/PA18, protocol=USART2 PA24/PA36 @ 1000000");

	return 0;
}
