/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Smart Watch - main entry: LVGL widgets demo.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/logging/log.h>
#include <lvgl.h>
#include <lv_demos.h>

LOG_MODULE_REGISTER(smart_watch, LOG_LEVEL_INF);

int main(void)
{
	const struct device *display_dev;

	LOG_INF("Smart Watch starting");

	display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	if (!device_is_ready(display_dev)) {
		LOG_ERR("Display device not ready");
		return 0;
	}
	LOG_INF("Display device ready: %s", display_dev->name);

	display_blanking_off(display_dev);
	LOG_INF("Display unblanked, launching widgets demo");

	lv_group_t *group = lv_group_create();
	lv_group_set_default(group);

	lv_demo_widgets();

	while (1) {
		uint32_t sleep_ms = lv_task_handler();
		k_msleep(MIN(sleep_ms, 5));
	}

	return 0;
}
