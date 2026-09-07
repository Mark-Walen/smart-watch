/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>

#include <zephyr/audio/codec.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/classic/a2dp.h>
#include <zephyr/bluetooth/classic/a2dp_codec_sbc.h>
#include <zephyr/bluetooth/classic/sdp.h>
#include <zephyr/bluetooth/sbc.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/ring_buffer.h>

LOG_MODULE_REGISTER(a2dp_speaker, LOG_LEVEL_INF);

#define A2DP_VERSION 0x0104
#define PCM_DMA_BLOCK_SIZE 960U
#define PCM_RING_SIZE 32768U
#define PCM_START_THRESHOLD 4096U
#define OUTPUT_VOLUME_DB 6

BT_A2DP_SBC_SINK_EP_DEFAULT(sbc_sink_ep);
BT_A2DP_SBC_EP_CFG_DEFAULT(sbc_cfg, A2DP_SBC_SAMP_FREQ_44100);

static struct bt_a2dp_stream sbc_stream;
static struct sbc_decoder sbc_decoder;
static uint8_t __aligned(4) pcm_ring_data[PCM_RING_SIZE];
static uint8_t __aligned(4) dma_block[PCM_DMA_BLOCK_SIZE];
static int16_t decoded_frame[256];
static struct ring_buf pcm_ring;
static const struct device *codec;
static uint32_t configured_rate;
static uint8_t configured_channels;
static bool codec_configured;
static bool codec_started;
static bool playback_primed;
static uint32_t underruns;
static uint32_t overflows;

static struct bt_sdp_attribute a2dp_sink_attrs[] = {
	BT_SDP_NEW_SERVICE,
	BT_SDP_LIST(
		BT_SDP_ATTR_SVCLASS_ID_LIST,
		BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 3),
		BT_SDP_DATA_ELEM_LIST(
			{
				BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
				BT_SDP_ARRAY_16(BT_SDP_AUDIO_SINK_SVCLASS)
			},
		)
	),
	BT_SDP_LIST(
		BT_SDP_ATTR_PROTO_DESC_LIST,
		BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 16),
		BT_SDP_DATA_ELEM_LIST(
			{
				BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 6),
				BT_SDP_DATA_ELEM_LIST(
					{
						BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
						BT_SDP_ARRAY_16(BT_SDP_PROTO_L2CAP)
					},
					{
						BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
						BT_SDP_ARRAY_16(BT_UUID_AVDTP_VAL)
					},
				)
			},
			{
				BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 6),
				BT_SDP_DATA_ELEM_LIST(
					{
						BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
						BT_SDP_ARRAY_16(BT_UUID_AVDTP_VAL)
					},
					{
						BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
						BT_SDP_ARRAY_16(0x0103)
					},
				)
			},
		)
	),
	BT_SDP_LIST(
		BT_SDP_ATTR_PROFILE_DESC_LIST,
		BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 8),
		BT_SDP_DATA_ELEM_LIST(
			{
				BT_SDP_TYPE_SIZE_VAR(BT_SDP_SEQ8, 6),
				BT_SDP_DATA_ELEM_LIST(
					{
						BT_SDP_TYPE_SIZE(BT_SDP_UUID16),
						BT_SDP_ARRAY_16(BT_SDP_ADVANCED_AUDIO_SVCLASS)
					},
					{
						BT_SDP_TYPE_SIZE(BT_SDP_UINT16),
						BT_SDP_ARRAY_16(A2DP_VERSION)
					},
				)
			},
		)
	),
	BT_SDP_SERVICE_NAME("SF32 A2DP Speaker"),
	BT_SDP_SUPPORTED_FEATURES(0x0001U),
};

static struct bt_sdp_record a2dp_sink_record = BT_SDP_RECORD(a2dp_sink_attrs);

static void codec_tx_done(const struct device *dev, void *user_data)
{
	uint32_t available;
	uint32_t copied;

	ARG_UNUSED(user_data);
	available = ring_buf_size_get(&pcm_ring);
	if (!playback_primed && available >= PCM_START_THRESHOLD) {
		playback_primed = true;
	}

	if (!playback_primed) {
		memset(dma_block, 0, sizeof(dma_block));
	} else {
		copied = ring_buf_get(&pcm_ring, dma_block, sizeof(dma_block));
		if (copied < sizeof(dma_block)) {
			memset(&dma_block[copied], 0, sizeof(dma_block) - copied);
			playback_primed = false;
			underruns++;
		}
	}

	(void)audio_codec_write(dev, dma_block, sizeof(dma_block));
}

static void codec_stop(void)
{
	if (codec_started) {
		(void)audio_codec_stop(codec, AUDIO_DAI_DIR_TX);
		codec_started = false;
	}
	(void)audio_codec_register_done_callback(codec, NULL, NULL, NULL, NULL);
	codec_configured = false;
	playback_primed = false;
	ring_buf_reset(&pcm_ring);
	LOG_INF("AUDAC stopped: underruns=%u overflows=%u", underruns, overflows);
}

static int codec_configure(uint32_t sample_rate)
{
	struct audio_codec_cfg cfg = {
		.dai_type = AUDIO_DAI_TYPE_PCM,
		.dai_cfg.pcm.dir = AUDIO_DAI_DIR_TX,
		.dai_cfg.pcm.pcm_width = AUDIO_PCM_WIDTH_16_BITS,
		.dai_cfg.pcm.channels = 1,
		.dai_cfg.pcm.block_size = PCM_DMA_BLOCK_SIZE,
		.dai_cfg.pcm.samplerate = (audio_pcm_rate_t)sample_rate,
		.dai_route = AUDIO_ROUTE_PLAYBACK,
	};
	audio_property_value_t volume = { .vol = OUTPUT_VOLUME_DB };
	int err;

	codec_stop();
	ring_buf_reset(&pcm_ring);
	underruns = 0;
	overflows = 0;

	err = audio_codec_configure(codec, &cfg);
	if (err == 0) {
		err = audio_codec_register_done_callback(codec, codec_tx_done, NULL, NULL, NULL);
	}
	if (err == 0) {
		err = audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME,
					       AUDIO_CHANNEL_ALL, volume);
	}
	if (err == 0) {
		codec_configured = true;
		configured_rate = sample_rate;
		LOG_INF("AUDAC configured: %u Hz, mono, 16-bit, volume=%d dB",
			configured_rate, OUTPUT_VOLUME_DB);
	}
	return err;
}

static void stream_configured(struct bt_a2dp_stream *stream)
{
	ARG_UNUSED(stream);
	LOG_INF("A2DP stream configured: %u Hz, source channels=%u",
		configured_rate, configured_channels);
}

static void stream_established(struct bt_a2dp_stream *stream)
{
	ARG_UNUSED(stream);
	LOG_INF("A2DP media stream established");
}

static void stream_released(struct bt_a2dp_stream *stream)
{
	ARG_UNUSED(stream);
	codec_stop();
	LOG_INF("A2DP media stream released");
}

static void stream_started(struct bt_a2dp_stream *stream)
{
	int err;

	ARG_UNUSED(stream);
	if (!codec_configured) {
		LOG_ERR("A2DP start without a configured AUDAC");
		return;
	}

	ring_buf_reset(&pcm_ring);
	playback_primed = false;
	(void)sbc_setup_decoder(&sbc_decoder);
	memset(dma_block, 0, sizeof(dma_block));
	err = audio_codec_write(codec, dma_block, sizeof(dma_block));
	if (err == 0) {
		err = audio_codec_start(codec, AUDIO_DAI_DIR_TX);
	}
	if (err != 0) {
		LOG_ERR("AUDAC start failed: %d", err);
		return;
	}
	codec_started = true;
	LOG_INF("A2DP playback started; buffering PCM");
}

static void stream_suspended(struct bt_a2dp_stream *stream)
{
	ARG_UNUSED(stream);
	codec_stop();
	LOG_INF("A2DP playback suspended");
}

static void put_decoded_pcm(const int16_t *samples, uint32_t bytes, uint8_t channels)
{
	uint32_t sample_count = bytes / sizeof(int16_t);
	uint32_t written;

	if (channels == 1U) {
		written = ring_buf_put(&pcm_ring, (const uint8_t *)samples, bytes);
	} else {
		int16_t mono[128];
		uint32_t frames = MIN(sample_count / channels, ARRAY_SIZE(mono));

		for (uint32_t frame = 0; frame < frames; frame++) {
			int32_t sum = 0;

			for (uint8_t channel = 0; channel < channels; channel++) {
				sum += samples[frame * channels + channel];
			}
			mono[frame] = (int16_t)(sum / channels);
		}
		written = ring_buf_put(&pcm_ring, (const uint8_t *)mono,
				       frames * sizeof(mono[0]));
		bytes = frames * sizeof(mono[0]);
	}
	if (written != bytes) {
		overflows++;
	}
}

static void stream_recv(struct bt_a2dp_stream *stream, struct net_buf *buf,
			uint16_t seq_num, uint32_t timestamp)
{
	const void *input;
	uint32_t input_size;
	uint8_t frame_count;
	uint8_t media_header;

	ARG_UNUSED(stream);
	ARG_UNUSED(seq_num);
	ARG_UNUSED(timestamp);
	if (buf->len < 1U || !codec_started) {
		return;
	}

	media_header = net_buf_pull_u8(buf);
	frame_count = BT_A2DP_SBC_MEDIA_HDR_NUM_FRAMES_GET(media_header);
	input = buf->data;
	input_size = buf->len;

	for (uint8_t frame = 0; frame < frame_count && input_size > 0U; frame++) {
		uint32_t output_size = sizeof(decoded_frame);
		int err = sbc_decode(&sbc_decoder, &input, &input_size,
				     decoded_frame, &output_size);

		if (err != 0) {
			LOG_WRN("SBC decode failed: %d", err);
			break;
		}
		put_decoded_pcm(decoded_frame, output_size, configured_channels);
	}
}

static struct bt_a2dp_stream_ops stream_ops = {
	.configured = stream_configured,
	.established = stream_established,
	.released = stream_released,
	.started = stream_started,
	.suspended = stream_suspended,
	.recv = stream_recv,
};

static void a2dp_connected(struct bt_a2dp *a2dp, int err)
{
	ARG_UNUSED(a2dp);
	LOG_INF("A2DP signaling connected: err=%d", err);
}

static void a2dp_disconnected(struct bt_a2dp *a2dp)
{
	ARG_UNUSED(a2dp);
	codec_stop();
	LOG_INF("A2DP signaling disconnected");
}

static int a2dp_config_req(struct bt_a2dp *a2dp, struct bt_a2dp_ep *ep,
			   struct bt_a2dp_codec_cfg *codec_cfg,
			   struct bt_a2dp_stream **stream, uint8_t *rsp_err_code)
{
	struct bt_a2dp_codec_sbc_params *params;
	int err;

	ARG_UNUSED(a2dp);
	ARG_UNUSED(ep);
	*sbc_cfg.codec_config = *codec_cfg->codec_config;
	params = (struct bt_a2dp_codec_sbc_params *)&codec_cfg->codec_config->codec_ie[0];
	configured_rate = bt_a2dp_sbc_get_sampling_frequency(params);
	configured_channels = bt_a2dp_sbc_get_channel_num(params);

	err = codec_configure(configured_rate);
	if (err != 0) {
		LOG_ERR("Rejecting A2DP configuration: AUDAC error=%d", err);
		/* Zephyr keeps the historical CONFIGURAION spelling in this API. */
		*rsp_err_code = BT_AVDTP_UNSUPPORTED_CONFIGURAION;
		return err;
	}

	bt_a2dp_stream_cb_register(&sbc_stream, &stream_ops);
	*stream = &sbc_stream;
	*rsp_err_code = 0;
	return 0;
}

static struct bt_a2dp_cb a2dp_callbacks = {
	.connected = a2dp_connected,
	.disconnected = a2dp_disconnected,
	.config_req = a2dp_config_req,
};

static void bluetooth_ready(int err)
{
	if (err != 0) {
		LOG_ERR("Bluetooth init failed: %d", err);
		return;
	}

	err = bt_sdp_register_service(&a2dp_sink_record);
	if (err == 0) {
		err = bt_a2dp_register_ep(&sbc_sink_ep, BT_AVDTP_AUDIO, BT_AVDTP_SINK);
	}
	if (err == 0) {
		err = bt_a2dp_register_cb(&a2dp_callbacks);
	}
	if (err == 0) {
		err = bt_br_set_connectable(true, NULL);
	}
	if (err == 0) {
		err = bt_br_set_discoverable(true, false);
	}
	if (err != 0) {
		LOG_ERR("A2DP registration/discoverability failed: %d", err);
		return;
	}

	LOG_INF("READY: pair phone with 'SF32-A2DP-Speaker', then play music");
}

int main(void)
{
	int err;

	ring_buf_init(&pcm_ring, sizeof(pcm_ring_data), pcm_ring_data);
	codec = DEVICE_DT_GET(DT_ALIAS(codec0));
	if (!device_is_ready(codec)) {
		err = device_init(codec);
		if (err != 0) {
			LOG_ERR("AUDAC initialization failed: %d", err);
			return 0;
		}
	}

	err = bt_enable(bluetooth_ready);
	if (err != 0) {
		LOG_ERR("Bluetooth enable failed: %d", err);
		return 0;
	}

	for (;;) {
		k_sleep(K_FOREVER);
	}
	return 0;
}
