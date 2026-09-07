/* SPDX-License-Identifier: Apache-2.0 */

#include <watch/network.h>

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
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

LOG_MODULE_REGISTER(mic_pan, LOG_LEVEL_INF);

#define SAMPLE_RATE_HZ 16000U
#define PCM_BLOCK_SIZE 320U
#define PCM_BLOCK_COUNT 64U
#define TX_DATA_SIZE 1280U
#define ADPCM_BLOCK_SIZE (PCM_BLOCK_SIZE / 4U)
#define ADPCM_CHUNK_SIZE TX_DATA_SIZE
#define MAX_BUFFERED_DURATION_MS 5000U
#define MAX_STREAM_DURATION_MS 60000U
#define MAX_PCM_BYTES (SAMPLE_RATE_HZ * 2U * MAX_BUFFERED_DURATION_MS / 1000U)
#define SERVER_PORT CONFIG_MIC_PAN_SERVER_PORT
#define CBOR_MAX 1536U
/*
 * The phone PAN uplink has multi-second stalls even though its average
 * throughput is sufficient for the 64 kbit/s ADPCM stream.  Keep enough
 * encoded audio queued to absorb a 7.68 s stall during the 20 s diagnostic.
 */
#define TX_DEPTH 48U

enum tx_kind { TX_ACK, TX_DATA, TX_END };

struct pcm_block {
	void *fifo_reserved;
	uint32_t length;
	uint8_t data[PCM_BLOCK_SIZE];
};

struct command {
	uint32_t id;
	uint32_t duration_ms;
	bool stream;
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
	bool timed_out;
};

K_MEM_SLAB_DEFINE(pcm_slab, sizeof(struct pcm_block), PCM_BLOCK_COUNT, 4);
K_FIFO_DEFINE(pcm_fifo);
K_MSGQ_DEFINE(command_queue, sizeof(struct command), 2, 4);
K_MSGQ_DEFINE(tx_queue, sizeof(struct tx_item), TX_DEPTH, 4);
K_MUTEX_DEFINE(socket_lock);
K_THREAD_STACK_DEFINE(mic_pan_net_stack, 6144);
K_THREAD_STACK_DEFINE(mic_pan_capture_stack, 6144);
K_THREAD_STACK_DEFINE(mic_pan_tx_stack, 8192);

static struct k_thread net_thread;
static struct k_thread capture_thread;
static struct k_thread tx_thread;
static const struct device *codec;
static uint8_t __aligned(4) recording[MAX_PCM_BYTES];
static struct capture_result result;
static atomic_t capture_requested;
static atomic_t recording_state;
static int client_fd = -1;
static bool codec_prepared;
static uint8_t wire_frame[sizeof(uint32_t) + CBOR_MAX];

struct ima_adpcm_state {
	int32_t predictor;
	int32_t index;
};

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
	bool ok = zcbor_map_start_encode(zse, 4) &&
		put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
		put_key(zse, "op") && put_text(zse, "device.hello") &&
		put_key(zse, "device_id") && put_text(zse, "sf32-watch") &&
		put_key(zse, "token") && put_text(zse, CONFIG_MIC_PAN_DEVICE_TOKEN) &&
		zcbor_map_end_encode(zse, 4);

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
			put_text(zse, result.stream ? "ima_adpcm" : "pcm_s16le") &&
			put_key(zse, "seq") && zcbor_uint32_put(zse, item->seq) &&
			put_key(zse, "offset") && zcbor_uint32_put(zse, item->offset) &&
			put_key(zse, "data") &&
			zcbor_bstr_encode_ptr(zse, (const char *)item->data, item->length) &&
			zcbor_map_end_encode(zse, 7);
	} else {
		ok = zcbor_map_start_encode(zse, 14) &&
			put_key(zse, "v") && zcbor_uint32_put(zse, 1) &&
			put_key(zse, "id") && zcbor_uint32_put(zse, result.id) &&
			put_key(zse, "op") && put_text(zse, "mic.end") &&
			put_key(zse, "samples") && zcbor_uint32_put(zse, result.bytes / 2U) &&
			put_key(zse, "bytes") && zcbor_uint32_put(zse, result.bytes) &&
			put_key(zse, "wire_bytes") && zcbor_uint32_put(zse, result.wire_bytes) &&
			put_key(zse, "encoding") &&
			put_text(zse, result.stream ? "ima_adpcm" : "pcm_s16le") &&
			put_key(zse, "dropped_blocks") && zcbor_uint32_put(zse, result.dropped_blocks) &&
			put_key(zse, "tx_dropped_blocks") && zcbor_uint32_put(zse, result.tx_dropped_blocks) &&
			put_key(zse, "peak") && zcbor_uint32_put(zse, result.peak) &&
			put_key(zse, "rms") && zcbor_uint32_put(zse, result.rms) &&
			put_key(zse, "clip_count") && zcbor_uint32_put(zse, result.clip_count) &&
			put_key(zse, "crc32") && zcbor_uint32_put(zse, result.crc32) &&
			put_key(zse, "timed_out") && zcbor_bool_put(zse, result.timed_out) &&
			zcbor_map_end_encode(zse, 14);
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

		k_msgq_get(&command_queue, &cmd, K_FOREVER);
		memset(&result, 0, sizeof(result));
		result.id = cmd.id;
		result.stream = cmd.stream;
		target = SAMPLE_RATE_HZ * 2U * cmd.duration_ms / 1000U;
		deadline = k_uptime_get() + cmd.duration_ms + 500U;
		rc = prepare_codec();
		if (rc == 0) { rc = audio_codec_start(codec, AUDIO_DAI_DIR_RX); }
		if (rc != 0) {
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
			if (!cmd.stream) {
				memcpy(&recording[result.bytes], block->data, count);
				result.crc32 = crc32_ieee_update(result.crc32, block->data, count);
				result.wire_bytes += count;
			}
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
			if (cmd.stream) {
				if (stream_item.length == 0U) {
					stream_item.id = cmd.id;
					stream_item.seq = seq++;
					stream_item.offset = result.bytes;
				}
				size_t encoded = ima_adpcm_encode(&adpcm, block->data, count,
					&stream_item.data[stream_item.length]);
				result.crc32 = crc32_ieee_update(result.crc32,
					&stream_item.data[stream_item.length], encoded);
				stream_item.length += encoded;
				result.wire_bytes += encoded;
				if (stream_item.length == ADPCM_CHUNK_SIZE) {
					if (k_msgq_put(&tx_queue, &stream_item, K_NO_WAIT) != 0) {
						result.tx_dropped_blocks += ADPCM_CHUNK_SIZE / ADPCM_BLOCK_SIZE;
					}
					stream_item.length = 0U;
				}
			}
			result.bytes += count;
			k_mem_slab_free(&pcm_slab, block);
		}
		result.timed_out = atomic_get(&capture_requested) && result.bytes < target;
		atomic_clear(&capture_requested);
		(void)audio_codec_stop(codec, AUDIO_DAI_DIR_RX);
		drain_pcm();
		if (cmd.stream && stream_item.length > 0U) {
			if (k_msgq_put(&tx_queue, &stream_item, K_NO_WAIT) != 0) {
				result.tx_dropped_blocks +=
					(stream_item.length + ADPCM_BLOCK_SIZE - 1U) / ADPCM_BLOCK_SIZE;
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
		if (item.kind == TX_END && !result.stream) {
			uint32_t seq = 0;
			for (uint32_t offset = 0; offset < result.bytes; offset += TX_DATA_SIZE) {
				struct tx_item data = { .kind = TX_DATA, .id = result.id, .seq = seq++,
					.offset = offset, .length = MIN(TX_DATA_SIZE, result.bytes - offset) };
				memcpy(data.data, &recording[offset], data.length);
				if (send_item(&data) != 0) { break; }
			}
		}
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
	ZCBOR_STATE_D(zsd, 2, payload, length, 1, 8);
	bool ok = zcbor_unordered_map_start_decode(zsd) &&
		zcbor_search_key_tstr_lit(zsd, "v") && zcbor_uint32_decode(zsd, &version) &&
		zcbor_search_key_tstr_lit(zsd, "id") && zcbor_uint32_decode(zsd, &cmd->id) &&
		zcbor_search_key_tstr_lit(zsd, "op") && zcbor_tstr_decode(zsd, &op) &&
		zcbor_search_key_tstr_lit(zsd, "duration_ms") &&
		zcbor_uint32_decode(zsd, &cmd->duration_ms) &&
		zcbor_search_key_tstr_lit(zsd, "stream") && zcbor_bool_decode(zsd, &cmd->stream) &&
		zcbor_unordered_map_end_decode(zsd);
	return ok && version == 1 && op.len == 9 && memcmp(op.value, "mic.start", 9) == 0;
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
		uint8_t payload[256];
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
			struct command cmd;
			if (length == 0 || length > sizeof(payload) || recv_all(fd, payload, length) != 0) { break; }
			if (!decode_start(payload, length, &cmd)) { queue_ack(0, -EBADMSG); continue; }
			uint32_t max_duration = cmd.stream ? MAX_STREAM_DURATION_MS :
				MAX_BUFFERED_DURATION_MS;
			if (cmd.duration_ms == 0 || cmd.duration_ms > max_duration) {
				queue_ack(cmd.id, -ERANGE);
			} else if (!atomic_cas(&recording_state, 0, 1)) {
				queue_ack(cmd.id, -EBUSY);
			} else {
				atomic_set(&capture_requested, 1);
				(void)k_msgq_put(&command_queue, &cmd, K_FOREVER);
			}
		}
		close_client(fd);
		atomic_clear(&capture_requested);
		LOG_WRN("PAN backend disconnected");
	}
}

int main(void)
{
	codec = DEVICE_DT_GET(DT_ALIAS(codec0));
	int rc = watch_network_init();
	if (rc != 0) { LOG_ERR("PAN init failed: %d", rc); return 0; }
	k_thread_create(&tx_thread, mic_pan_tx_stack, K_THREAD_STACK_SIZEOF(mic_pan_tx_stack), tx_entry,
		NULL, NULL, NULL, 5, 0, K_NO_WAIT);
	k_thread_create(&capture_thread, mic_pan_capture_stack, K_THREAD_STACK_SIZEOF(mic_pan_capture_stack), capture_entry,
		NULL, NULL, NULL, 4, 0, K_NO_WAIT);
	k_thread_create(&net_thread, mic_pan_net_stack, K_THREAD_STACK_SIZEOF(mic_pan_net_stack), net_entry,
		NULL, NULL, NULL, 7, 0, K_NO_WAIT);
	LOG_INF("mic PAN diagnostic ready; backend TCP port %d", SERVER_PORT);
	return 0;
}
