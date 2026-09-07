/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * OSPTEK AM213Q410502LK (CO5300) QSPI display driver for the SF32LB52 LCDC.
 */

#define DT_DRV_COMPAT osptek_am213q410502lk

#include <errno.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/sys_io.h>

#include <register.h>

LOG_MODULE_REGISTER(am213q410502lk, CONFIG_DISPLAY_LOG_LEVEL);

#define PANEL_WIDTH       410U
#define PANEL_HEIGHT      502U
#define PANEL_X_OFFSET    22U
#define PANEL_QSPI_HZ     40000000U
#define CO5300_WRITE_CMD  0x02U
#define CO5300_WRITE_DATA 0x32U

#define LCDC_SETTING    offsetof(LCD_IF_TypeDef, SETTING)
#define LCD_CONF        offsetof(LCD_IF_TypeDef, LCD_CONF)
#define LCD_IF_CONF     offsetof(LCD_IF_TypeDef, LCD_IF_CONF)
#define LCD_WR          offsetof(LCD_IF_TypeDef, LCD_WR)
#define LCD_SINGLE      offsetof(LCD_IF_TypeDef, LCD_SINGLE)
#define LCD_SPI_IF_CONF offsetof(LCD_IF_TypeDef, SPI_IF_CONF)
#define LCD_STATUS      offsetof(LCD_IF_TypeDef, STATUS)

struct am213_config {
	uintptr_t base;
	const struct pinctrl_dev_config *pincfg;
	struct sf32lb_clock_dt_spec clock;
};

struct am213_data {
	struct k_mutex lock;
	bool blanked;
};

struct panel_init_cmd {
	uint8_t command;
	uint8_t length;
	uint8_t delay_ms;
	uint8_t data[4];
};

static const struct panel_init_cmd panel_init[] = {
	{0xFE, 1, 0, {0x00}},
	{0xC4, 1, 0, {0x80}},
	{0x3A, 1, 0, {0x55}},
	{0x35, 1, 0, {0x00}},
	{0x53, 1, 0, {0x20}},
	{0x51, 1, 0, {0xFF}},
	{0x63, 1, 0, {0xFF}},
	{0x2A, 4, 0, {0x00, 0x16, 0x01, 0xAF}},
	{0x2B, 4, 0, {0x00, 0x00, 0x01, 0xF5}},
	{0x11, 0, 60, {0}},
	{0x29, 0, 0, {0}},
};

static inline void wait_lcdc(const struct am213_config *config)
{
	while (sys_test_bit(config->base + LCD_SINGLE, LCD_IF_LCD_SINGLE_LCD_BUSY_Pos) ||
	       sys_test_bit(config->base + LCD_STATUS, LCD_IF_STATUS_LCD_BUSY_Pos)) {
	}
}

static inline void set_sequence_end(const struct am213_config *config, bool end)
{
	wait_lcdc(config);
	if (end) {
		sys_set_bit(config->base + LCD_SPI_IF_CONF,
			    LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS_Pos);
	} else {
		sys_clear_bit(config->base + LCD_SPI_IF_CONF,
			      LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS_Pos);
	}
}

static void write_qspi(const struct am213_config *config, uint32_t address,
		       const uint8_t *data, size_t length)
{
	uint32_t spi_conf;

	wait_lcdc(config);
	set_sequence_end(config, length == 0U);

	spi_conf = sys_read32(config->base + LCD_SPI_IF_CONF);
	spi_conf &= ~(LCD_IF_SPI_IF_CONF_RD_LEN_Msk |
		      LCD_IF_SPI_IF_CONF_SPI_RD_MODE_Msk |
		      LCD_IF_SPI_IF_CONF_WR_LEN_Msk);
	spi_conf |= FIELD_PREP(LCD_IF_SPI_IF_CONF_WR_LEN_Msk, 3U);
	sys_write32(spi_conf, config->base + LCD_SPI_IF_CONF);
	sys_write32(address, config->base + LCD_WR);
	/* The 32-bit QSPI opcode/command is the address phase, not pixel data. */
	sys_write32(LCD_IF_LCD_SINGLE_WR_TRIG, config->base + LCD_SINGLE);

	while (length > 0U) {
		uint32_t value = 0U;
		uint32_t count = MIN(length, 4U);

		for (uint32_t i = 0U; i < count; i++) {
			value = (value << 8) | *data++;
		}
		length -= count;

		wait_lcdc(config);
		set_sequence_end(config, length == 0U);
		spi_conf = sys_read32(config->base + LCD_SPI_IF_CONF);
		spi_conf &= ~LCD_IF_SPI_IF_CONF_WR_LEN_Msk;
		spi_conf |= FIELD_PREP(LCD_IF_SPI_IF_CONF_WR_LEN_Msk, count - 1U);
		sys_write32(spi_conf, config->base + LCD_SPI_IF_CONF);
		sys_write32(value, config->base + LCD_WR);
		sys_write32(LCD_IF_LCD_SINGLE_WR_TRIG | LCD_IF_LCD_SINGLE_TYPE,
			    config->base + LCD_SINGLE);
	}

	wait_lcdc(config);
}

static void write_command(const struct am213_config *config, uint8_t command,
			  const uint8_t *data, size_t length)
{
	uint32_t address = (CO5300_WRITE_CMD << 24) | ((uint32_t)command << 8);

	write_qspi(config, address, data, length);
}

static int set_window(const struct am213_config *config, uint16_t x, uint16_t y,
		      uint16_t width, uint16_t height)
{
	uint16_t x0 = x + PANEL_X_OFFSET;
	uint16_t x1 = x0 + width - 1U;
	uint16_t y1 = y + height - 1U;
	uint8_t column[] = {x0 >> 8, x0, x1 >> 8, x1};
	uint8_t row[] = {y >> 8, y, y1 >> 8, y1};

	write_command(config, 0x2A, column, sizeof(column));
	write_command(config, 0x2B, row, sizeof(row));
	return 0;
}

static int am213_blanking_on(const struct device *dev)
{
	const struct am213_config *config = dev->config;
	struct am213_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	write_command(config, 0x28, NULL, 0U);
	data->blanked = true;
	k_mutex_unlock(&data->lock);
	return 0;
}

static int am213_blanking_off(const struct device *dev)
{
	const struct am213_config *config = dev->config;
	struct am213_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	write_command(config, 0x29, NULL, 0U);
	data->blanked = false;
	k_mutex_unlock(&data->lock);
	return 0;
}

static int am213_write(const struct device *dev, const uint16_t x, const uint16_t y,
		       const struct display_buffer_descriptor *desc, const void *buf)
{
	const struct am213_config *config = dev->config;
	struct am213_data *data = dev->data;
	const uint8_t *pixels = buf;
	uint32_t address = (CO5300_WRITE_DATA << 24) | (0x2CU << 8);
	size_t row_bytes;

	if (buf == NULL || desc->width == 0U || desc->height == 0U ||
	    desc->pitch < desc->width || x + desc->width > PANEL_WIDTH ||
	    y + desc->height > PANEL_HEIGHT) {
		return -EINVAL;
	}

	row_bytes = desc->width * sizeof(uint16_t);
	if (desc->buf_size < desc->pitch * desc->height * sizeof(uint16_t)) {
		return -EINVAL;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (desc->pitch == desc->width) {
		set_window(config, x, y, desc->width, desc->height);
		write_qspi(config, address, pixels, row_bytes * desc->height);
	} else {
		for (uint16_t row = 0U; row < desc->height; row++) {
			set_window(config, x, y + row, desc->width, 1U);
			write_qspi(config, address, pixels, row_bytes);
			pixels += desc->pitch * sizeof(uint16_t);
		}
	}
	k_mutex_unlock(&data->lock);
	return 0;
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
	uint32_t spi_conf;
	uint32_t lcd_conf;
	uint32_t lcdc_hz;
	uint32_t divider;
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
	ret = sf32lb_clock_control_get_rate_dt(&config->clock, &lcdc_hz);
	if (ret < 0) {
		return ret;
	}

	k_mutex_init(&data->lock);
	sys_set_bit(config->base + LCDC_SETTING, LCD_IF_SETTING_AUTO_GATE_EN_Pos);

	lcd_conf = sys_read32(config->base + LCD_CONF);
	lcd_conf &= ~(LCD_IF_LCD_CONF_LCD_INTF_SEL_Msk | LCD_IF_LCD_CONF_TARGET_LCD_Msk);
	lcd_conf |= FIELD_PREP(LCD_IF_LCD_CONF_LCD_INTF_SEL_Msk, 1U);
	sys_write32(lcd_conf, config->base + LCD_CONF);

	divider = DIV_ROUND_UP(lcdc_hz, PANEL_QSPI_HZ);
	divider = CLAMP(divider, 2U, 0xFFU);
	spi_conf = LCD_IF_SPI_IF_CONF_SPI_CS_AUTO_DIS |
		   LCD_IF_SPI_IF_CONF_SPI_CLK_AUTO_DIS |
		   LCD_IF_SPI_IF_CONF_SPI_CS_NO_IDLE |
		   LCD_IF_SPI_IF_CONF_3LINE_4_DATA_LINE |
		   LCD_IF_SPI_IF_CONF_SPI_CLK_INIT |
		   FIELD_PREP(LCD_IF_SPI_IF_CONF_CLK_DIV_Msk, divider);
	sys_write32(spi_conf, config->base + LCD_SPI_IF_CONF);

	sys_clear_bit(config->base + LCD_IF_CONF, LCD_IF_LCD_IF_CONF_LCD_RSTB_Pos);
	k_msleep(10);
	sys_set_bit(config->base + LCD_IF_CONF, LCD_IF_LCD_IF_CONF_LCD_RSTB_Pos);
	k_msleep(150);

	for (size_t i = 0U; i < ARRAY_SIZE(panel_init); i++) {
		write_command(config, panel_init[i].command, panel_init[i].data,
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
