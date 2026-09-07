/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/bringup.h>
#include <watch/imu.h>
#include <watch/light.h>
#include <watch/magnetometer.h>

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>

LOG_MODULE_REGISTER(watch_bringup, LOG_LEVEL_INF);

#define DISPLAY_WIDTH 410U
#define DISPLAY_HEIGHT 502U
#define DISPLAY_ROWS_PER_WRITE 10U
#define MAX30102_I2C_ADDRESS 0x57U
#define MAX30102_REG_REV_ID 0xfeU
#define MAX30102_REG_PART_ID 0xffU
#define MAX30102_PART_ID 0x15U

static const struct device *const display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
#define MAX30102_I2C_NODE DT_NODELABEL(i2c2)
static const struct device *const max30102_i2c = DEVICE_DT_GET(MAX30102_I2C_NODE);
#if DT_NODE_HAS_STATUS(DT_CHOSEN(zephyr_touch), okay)
static const struct device *const touch = DEVICE_DT_GET(DT_CHOSEN(zephyr_touch));
#endif
static uint16_t display_buffer[DISPLAY_WIDTH * DISPLAY_ROWS_PER_WRITE];
#if DT_NODE_HAS_STATUS(DT_CHOSEN(zephyr_touch), okay)
static int32_t touch_x;
static int32_t touch_y;
#endif

static int32_t milli(double value)
{
	return (int32_t)(value * 1000.0);
}

int watch_bringup_sensor_snapshot(void)
{
	struct watch_vec3_sample accel = {0};
	struct watch_vec3_sample gyro = {0};
	struct watch_vec3_sample mag = {0};
	struct watch_light_sample light_sample = {0};
	int accel_ret = watch_imu_read_accel(&accel);
	int gyro_ret = watch_imu_read_gyro(&gyro);
	int mag_ret = watch_magnetometer_read(&mag);
	int light_ret = watch_light_read(&light_sample);

	if (accel_ret == 0) {
		LOG_INF("SENSOR PASS accel_milli: x=%d y=%d z=%d",
			milli(accel.x), milli(accel.y), milli(accel.z));
	} else {
		LOG_ERR("SENSOR FAIL accel: %d", accel_ret);
	}
	if (gyro_ret == 0) {
		LOG_INF("SENSOR PASS gyro_milli: x=%d y=%d z=%d",
			milli(gyro.x), milli(gyro.y), milli(gyro.z));
	} else {
		LOG_ERR("SENSOR FAIL gyro: %d", gyro_ret);
	}
	if (mag_ret == 0) {
		LOG_INF("SENSOR PASS mag_milli: x=%d y=%d z=%d",
			milli(mag.x), milli(mag.y), milli(mag.z));
	} else {
		LOG_ERR("SENSOR FAIL mag: %d", mag_ret);
	}
	if (light_ret == 0) {
		LOG_INF("SENSOR PASS light_millilux=%d", milli(light_sample.lux));
	} else {
		LOG_ERR("SENSOR FAIL light: %d", light_ret);
	}

	return accel_ret != 0 ? accel_ret : gyro_ret != 0 ? gyro_ret :
		mag_ret != 0 ? mag_ret : light_ret;
}

static uint16_t test_color(uint16_t y)
{
	if (y < DISPLAY_HEIGHT / 5U) {
		return 0xf800U;
	}
	if (y < DISPLAY_HEIGHT * 2U / 5U) {
		return 0x07e0U;
	}
	if (y < DISPLAY_HEIGHT * 3U / 5U) {
		return 0x001fU;
	}
	if (y < DISPLAY_HEIGHT * 4U / 5U) {
		return 0xffffU;
	}
	return 0x0000U;
}

static int display_test_pattern(void)
{
	struct display_buffer_descriptor desc = {
		.pitch = DISPLAY_WIDTH,
		.width = DISPLAY_WIDTH,
	};
	int ret;

	if (!device_is_ready(display)) {
		ret = device_init(display);
		if (ret < 0) {
			LOG_ERR("AMOLED FAIL: deferred init returned %d", ret);
			return ret;
		}
	}
	if (!device_is_ready(display)) {
		LOG_ERR("AMOLED FAIL: display device not ready");
		return -ENODEV;
	}
	ret = display_blanking_off(display);
	if (ret < 0 && ret != -ENOSYS) {
		LOG_ERR("AMOLED FAIL: blanking off returned %d", ret);
		return ret;
	}

	for (uint16_t y = 0; y < DISPLAY_HEIGHT; y += DISPLAY_ROWS_PER_WRITE) {
		uint16_t rows = MIN(DISPLAY_ROWS_PER_WRITE, DISPLAY_HEIGHT - y);
		for (size_t i = 0; i < DISPLAY_WIDTH * rows; i++) {
			display_buffer[i] = sys_cpu_to_be16(test_color(y + i / DISPLAY_WIDTH));
		}
		desc.height = rows;
		desc.buf_size = DISPLAY_WIDTH * rows * sizeof(uint16_t);
		ret = display_write(display, 0, y, &desc, display_buffer);
		if (ret < 0) {
			LOG_ERR("AMOLED FAIL: write y=%u returned %d", y, ret);
			return ret;
		}
	}
	LOG_INF("AMOLED PASS: red/green/blue/white/black bands written");
	return 0;
}

#if DT_NODE_HAS_STATUS(DT_CHOSEN(zephyr_touch), okay)
static void touch_event(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
	if (event->code == INPUT_ABS_X) {
		touch_x = event->value;
	} else if (event->code == INPUT_ABS_Y) {
		touch_y = event->value;
	} else if (event->code == INPUT_BTN_TOUCH && event->sync) {
		LOG_INF("TOUCH PASS: %s x=%d y=%d", event->value ? "press" : "release",
			touch_x, touch_y);
	}
}

INPUT_CALLBACK_DEFINE(touch, touch_event, NULL);
#endif

static int max30102_probe(void)
{
	uint8_t part_id = 0;
	uint8_t rev_id = 0;
	int ret;

	LOG_INF("MAX30102 test started first: I2C2 SDA=PA28 SCL=PA29 addr=0x57");
	if (!device_is_ready(max30102_i2c)) {
		LOG_ERR("MAX30102 FAIL: I2C2 device not ready");
		return -ENODEV;
	}

	ret = i2c_reg_read_byte(max30102_i2c, MAX30102_I2C_ADDRESS,
				MAX30102_REG_PART_ID, &part_id);
	if (ret < 0) {
		LOG_ERR("MAX30102 FAIL: PART_ID read returned %d", ret);
		return ret;
	}
	ret = i2c_reg_read_byte(max30102_i2c, MAX30102_I2C_ADDRESS,
				MAX30102_REG_REV_ID, &rev_id);
	if (ret < 0) {
		LOG_ERR("MAX30102 FAIL: REV_ID read returned %d", ret);
		return ret;
	}
	if (part_id != MAX30102_PART_ID) {
		LOG_ERR("MAX30102 FAIL: part_id=0x%02x expected=0x%02x rev_id=0x%02x",
			part_id, MAX30102_PART_ID, rev_id);
		return -ENODEV;
	}

	LOG_INF("MAX30102 PASS: part_id=0x%02x rev_id=0x%02x", part_id, rev_id);
	return 0;
}

int watch_bringup_init(void)
{
	int max30102_ret = max30102_probe();

	LOG_INF("AMOLED test starting after MAX30102");
	int display_ret = display_test_pattern();

	return max30102_ret != 0 ? max30102_ret : display_ret;
}
