/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * OSPTEK AM213Q410502LK (CO5300) QSPI display driver for the SF32LB52 LCDC.
 */

#define DT_DRV_COMPAT osptek_am213q410502lk

#include <errno.h>
#include <string.h>
#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/sys_io.h>

#include <bf0_hal.h>
#include <register.h>

LOG_MODULE_REGISTER(am213q410502lk, CONFIG_DISPLAY_LOG_LEVEL);

#define PANEL_WIDTH       410U
#define PANEL_HEIGHT      502U
#define PANEL_X_OFFSET    22U
#define PANEL_QSPI_HZ     40000000U
#define CO5300_WRITE_CMD  0x02U
#define CO5300_WRITE_DATA 0x32U

#define LCD_CONF        offsetof(LCD_IF_TypeDef, LCD_CONF)
#define LCD_IF_CONF     offsetof(LCD_IF_TypeDef, LCD_IF_CONF)

struct am213_config {
	uintptr_t base;
	const struct pinctrl_dev_config *pincfg;
	struct sf32lb_clock_dt_spec clock;
};

struct am213_data {
	struct k_mutex lock;
	LCDC_HandleTypeDef hlcdc;
	bool blanked;
	uint16_t diagnostic_writes;
};

struct panel_init_cmd {
	uint8_t command;
	uint8_t length;
	uint8_t delay_ms;
	uint8_t data[4];
};

static const struct panel_init_cmd panel_init[] = {
	{0xFE, 1, 0, {0x00}},
	{0x11, 0, 120, {0}},
	{0xFE, 1, 0, {0x00}},
	{0xC4, 1, 0, {0x80}},
	{0x3A, 1, 0, {0x55}},
	{0x53, 1, 0, {0x20}},
	{0x63, 1, 0, {0xFF}},
	{0x2A, 4, 0, {0x00, 0x16, 0x01, 0xAF}},
	{0x2B, 4, 0, {0x00, 0x00, 0x01, 0xF5}},
	{0x29, 0, 60, {0}},
	{0x51, 1, 0, {0xFF}},
	{0x58, 1, 10, {0x07}},
};

static void write_command(struct am213_data *data, uint8_t command,
			  const uint8_t *payload, size_t length)
{
	uint32_t address = (CO5300_WRITE_CMD << 24) | ((uint32_t)command << 8);

	HAL_LCDC_WriteU32Reg(&data->hlcdc, address, (uint8_t *)payload, length);
}

static int set_window(struct am213_data *data, uint16_t x, uint16_t y,
		      uint16_t width, uint16_t height)
{
	uint16_t x0 = x + PANEL_X_OFFSET;
	uint16_t x1 = x0 + width - 1U;
	uint16_t y1 = y + height - 1U;
	uint8_t column[] = {x0 >> 8, x0, x1 >> 8, x1};
	uint8_t row[] = {y >> 8, y, y1 >> 8, y1};

	write_command(data, 0x2A, column, sizeof(column));
	write_command(data, 0x2B, row, sizeof(row));
	return 0;
}

static int am213_blanking_on(const struct device *dev)
{
	struct am213_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	write_command(data, 0x28, NULL, 0U);
	data->blanked = true;
	k_mutex_unlock(&data->lock);
	return 0;
}

static int am213_blanking_off(const struct device *dev)
{
	struct am213_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	write_command(data, 0x29, NULL, 0U);
	data->blanked = false;
	k_mutex_unlock(&data->lock);
	return 0;
}

static int am213_write(const struct device *dev, const uint16_t x, const uint16_t y,
		       const struct display_buffer_descriptor *desc, const void *buf)
{
	struct am213_data *data = dev->data;
	const uint8_t *pixels = buf;
	uint32_t address = (CO5300_WRITE_DATA << 24) | (0x2CU << 8);
	HAL_StatusTypeDef hal_ret;

	if (buf == NULL || desc->width == 0U || desc->height == 0U ||
	    desc->pitch < desc->width || x + desc->width > PANEL_WIDTH ||
	    y + desc->height > PANEL_HEIGHT) {
		return -EINVAL;
	}

	if (desc->buf_size < desc->pitch * desc->height * sizeof(uint16_t)) {
		return -EINVAL;
	}

	if (data->diagnostic_writes < 4U ||
	    (data->diagnostic_writes >= 50U && data->diagnostic_writes < 66U)) {
		const uint8_t *sample = buf;

		LOG_INF("write[%u]: (%u,%u) %ux%u pitch=%u bytes=%u data=%02x %02x %02x %02x",
			data->diagnostic_writes, x, y, desc->width, desc->height, desc->pitch,
			(uint32_t)desc->buf_size, sample[0], sample[1], sample[2], sample[3]);
	}
	data->diagnostic_writes++;

	k_mutex_lock(&data->lock, K_FOREVER);
	/* LCDC fetches pixels using DMA, so make CPU writes visible first. */
	(void)sys_cache_data_flush_range((void *)buf,
					 desc->pitch * desc->height * sizeof(uint16_t));
	set_window(data, x, y, desc->width, desc->height);
	hal_ret = HAL_LCDC_SetROIArea(&data->hlcdc, x, y,
				       x + desc->width - 1U, y + desc->height - 1U);
	if (hal_ret == HAL_OK) {
		if (desc->pitch == desc->width) {
			hal_ret = HAL_LCDC_LayerSetData(&data->hlcdc, HAL_LCDC_LAYER_DEFAULT,
						     (uint8_t *)pixels, x, y,
						     x + desc->width - 1U,
						     y + desc->height - 1U);
		} else {
			hal_ret = HAL_LCDC_LayerSetDataExt(&data->hlcdc,
						    HAL_LCDC_LAYER_DEFAULT,
						    (uint8_t *)pixels, x, y,
						    x + desc->width - 1U,
						    y + desc->height - 1U,
						    desc->pitch);
		}
	}
	if (hal_ret == HAL_OK) {
		hal_ret = HAL_LCDC_SendLayerData2Reg(&data->hlcdc, address, 4U);
	}
	k_mutex_unlock(&data->lock);
	return hal_ret == HAL_OK ? 0 : -EIO;
}

static void am213_get_capabilities(const struct device *dev,
				   struct display_capabilities *capabilities)
{
	ARG_UNUSED(dev);
	memset(capabilities, 0, sizeof(*capabilities));
	capabilities->x_resolution = PANEL_WIDTH;
	capabilities->y_resolution = PANEL_HEIGHT;
	capabilities->supported_pixel_formats = PIXEL_FORMAT_RGB_565;
	capabilities->current_pixel_format = PIXEL_FORMAT_RGB_565;
	capabilities->current_orientation = DISPLAY_ORIENTATION_NORMAL;
}

static int am213_set_pixel_format(const struct device *dev,
				  enum display_pixel_format pixel_format)
{
	ARG_UNUSED(dev);
	return pixel_format == PIXEL_FORMAT_RGB_565 ? 0 : -ENOTSUP;
}

static int am213_set_orientation(const struct device *dev,
				 enum display_orientation orientation)
{
	ARG_UNUSED(dev);
	return orientation == DISPLAY_ORIENTATION_NORMAL ? 0 : -ENOTSUP;
}

static int am213_init(const struct device *dev)
{
	const struct am213_config *config = dev->config;
	struct am213_data *data = dev->data;
	int ret;

	if (!sf32lb_clock_is_ready_dt(&config->clock)) {
		return -ENODEV;
	}
	ret = sf32lb_clock_control_on_dt(&config->clock);
	if (ret < 0) {
		return ret;
	}
	ret = pinctrl_apply_state(config->pincfg, PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		return ret;
	}
	k_mutex_init(&data->lock);
	memset(&data->hlcdc, 0, sizeof(data->hlcdc));
	data->hlcdc.Instance = (LCD_IF_TypeDef *)config->base;
	data->hlcdc.Init.lcd_itf = LCDC_INTF_SPI_DCX_4DATA;
	data->hlcdc.Init.freq = PANEL_QSPI_HZ;
	data->hlcdc.Init.color_mode = LCDC_PIXEL_FORMAT_RGB565;
	data->hlcdc.Init.cfg.spi.dummy_clock = 0U;
	data->hlcdc.Init.cfg.spi.syn_mode = HAL_LCDC_SYNC_DISABLE;
	data->hlcdc.Init.cfg.spi.vsyn_polarity = 1U;
	data->hlcdc.Init.cfg.spi.vsyn_delay_us = 0U;
	data->hlcdc.Init.cfg.spi.hsyn_num = 0U;
	if (HAL_LCDC_Init(&data->hlcdc) != HAL_OK ||
	    HAL_LCDC_LayerSetFormat(&data->hlcdc, HAL_LCDC_LAYER_DEFAULT,
				    LCDC_PIXEL_FORMAT_RGB565) != HAL_OK) {
		return -EIO;
	}

	/* Match the known-good SiFli BSP_LCD_Reset(1, 0, 1) pulse on PA00. */
	sys_set_bit(config->base + LCD_IF_CONF, LCD_IF_LCD_IF_CONF_LCD_RSTB_Pos);
	k_msleep(10);
	sys_clear_bit(config->base + LCD_IF_CONF, LCD_IF_LCD_IF_CONF_LCD_RSTB_Pos);
	k_msleep(10);
	sys_set_bit(config->base + LCD_IF_CONF, LCD_IF_LCD_IF_CONF_LCD_RSTB_Pos);
	k_msleep(50);

	for (size_t i = 0U; i < ARRAY_SIZE(panel_init); i++) {
		write_command(data, panel_init[i].command, panel_init[i].data,
			      panel_init[i].length);
		if (panel_init[i].delay_ms != 0U) {
			k_msleep(panel_init[i].delay_ms);
		}
	}

	data->blanked = false;
	LOG_INF("AM213Q410502LK ready: %ux%u RGB565, CO5300 QSPI %u MHz",
		PANEL_WIDTH, PANEL_HEIGHT, PANEL_QSPI_HZ / 1000000U);
	return 0;
}

static DEVICE_API(display, am213_api) = {
	.blanking_on = am213_blanking_on,
	.blanking_off = am213_blanking_off,
	.write = am213_write,
	.get_capabilities = am213_get_capabilities,
	.set_pixel_format = am213_set_pixel_format,
	.set_orientation = am213_set_orientation,
};

#define AM213_DEFINE(inst)                                                                    \
	PINCTRL_DT_INST_DEFINE(inst);                                                           \
	static struct am213_data am213_data_##inst;                                             \
	static const struct am213_config am213_config_##inst = {                                \
		.base = DT_REG_ADDR(DT_INST_PARENT(inst)),                                        \
		.pincfg = PINCTRL_DT_INST_DEV_CONFIG_GET(inst),                                   \
		.clock = SF32LB_CLOCK_DT_INST_PARENT_SPEC_GET(inst),                              \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(inst, am213_init, NULL, &am213_data_##inst, &am213_config_##inst, \
			      POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY, &am213_api);

DT_INST_FOREACH_STATUS_OKAY(AM213_DEFINE)
