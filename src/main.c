/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#if defined(CONFIG_BOARD_SF32LB52_DEVKIT_NANO)
#include <watch/bringup.h>
#include <watch/buttons.h>
#include <watch/haptics.h>
#include <watch/imu.h>
#include <watch/light.h>
#include <watch/magnetometer.h>
#include <watch/network.h>
#include <watch/speaker.h>
#endif

#if defined(CONFIG_HAZEL)
#include <hazel/hazel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#elif defined(CONFIG_LVGL)
#include <lvgl.h>
#include <lvgl_zephyr.h>
#include <stdio.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#endif

LOG_MODULE_REGISTER(smart_watch, LOG_LEVEL_INF);

#if defined(CONFIG_LVGL) && !defined(CONFIG_HAZEL)
static lv_obj_t *lvgl_status_label;
static uint32_t lvgl_click_count;

static void lvgl_test_click(lv_event_t *event)
{
	ARG_UNUSED(event);
	lvgl_click_count++;
	lv_label_set_text_fmt(lvgl_status_label, "Touch OK: %u", lvgl_click_count);
	LOG_INF("LVGL touch event: count=%u", lvgl_click_count);
}

static void run_lvgl_test(void)
{
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	lv_obj_t *screen;
	lv_obj_t *title;
	lv_obj_t *color_row;
	lv_obj_t *button;
	lv_obj_t *button_label;
	static const uint32_t colors[] = {0xff3030, 0x30ff60, 0x3080ff};
	int ret;

	if (!device_is_ready(display)) {
		LOG_ERR("LVGL FAIL: display device not ready");
		return;
	}

	ret = lvgl_init();
	if (ret < 0) {
		LOG_ERR("LVGL FAIL: initialization returned %d", ret);
		return;
	}

	screen = lv_screen_active();
	lv_obj_set_style_bg_color(screen, lv_color_hex(0x00ff00), 0);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

	title = lv_label_create(screen);
	lv_label_set_text(title, "AMOLED + LVGL");
	lv_obj_set_style_text_font(title, &lv_font_montserrat_22, 0);
	lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), 0);
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 52);

	color_row = lv_obj_create(screen);
	lv_obj_remove_style_all(color_row);
	lv_obj_set_size(color_row, 300, 70);
	lv_obj_set_flex_flow(color_row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(color_row, LV_FLEX_ALIGN_SPACE_EVENLY,
			      LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_align(color_row, LV_ALIGN_CENTER, 0, -55);
	for (size_t i = 0; i < ARRAY_SIZE(colors); i++) {
		lv_obj_t *swatch = lv_obj_create(color_row);
		lv_obj_set_size(swatch, 70, 56);
		lv_obj_set_style_radius(swatch, 12, 0);
		lv_obj_set_style_border_width(swatch, 0, 0);
		lv_obj_set_style_bg_color(swatch, lv_color_hex(colors[i]), 0);
		lv_obj_set_style_bg_opa(swatch, LV_OPA_COVER, 0);
	}

	button = lv_button_create(screen);
	lv_obj_set_size(button, 190, 70);
	lv_obj_align(button, LV_ALIGN_CENTER, 0, 55);
	lv_obj_add_event_cb(button, lvgl_test_click, LV_EVENT_CLICKED, NULL);
	button_label = lv_label_create(button);
	lv_label_set_text(button_label, "TOUCH TEST");
	lv_obj_center(button_label);

	lvgl_status_label = lv_label_create(screen);
	lv_label_set_text(lvgl_status_label, "LVGL render OK");
	lv_obj_set_style_text_color(lvgl_status_label, lv_color_hex(0xa8b3c7), 0);
	lv_obj_align(lvgl_status_label, LV_ALIGN_BOTTOM_MID, 0, -55);

	lv_timer_handler();
	ret = display_blanking_off(display);
	if (ret < 0 && ret != -ENOSYS) {
		LOG_ERR("LVGL FAIL: blanking off returned %d", ret);
		return;
	}
	LOG_INF("LVGL PASS: native 410x502 test screen started");

	for (;;) {
		uint32_t sleep_ms = lv_timer_handler();
		k_sleep(K_MSEC(CLAMP(sleep_ms, 1U, 20U)));
	}
}
#endif

#if defined(CONFIG_BOARD_SF32LB52_DEVKIT_NANO)
static void watch_platform_init(void)
{
	int haptic_ret = watch_haptics_init();
	int imu_ret = watch_imu_init();
	int mag_ret = watch_magnetometer_init();
	int bringup_ret = watch_bringup_init();
	int buttons_ret = watch_buttons_init();
	int speaker_ret = watch_speaker_init();
	int network_ret = watch_network_init();

	LOG_INF("New-board bring-up: haptic=%d imu=%d mag=%d max30102_amoled=%d key=%d speaker=%d network=%d light=SKIPPED sd=SKIPPED",
		haptic_ret, imu_ret, mag_ret, bringup_ret, buttons_ret, speaker_ret, network_ret);
}
#endif

int main(void)
{
#if defined(CONFIG_BOARD_SF32LB52_DEVKIT_NANO)
	watch_platform_init();
#endif

#if defined(CONFIG_HAZEL)
	extern hazel_app_t demo_app;
	const struct device *display = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
	if (!device_is_ready(display)) {
		LOG_ERR("Display device not ready");
		return 0;
	}
	display_blanking_off(display);
	hazel_init();
	hazel_open(&demo_app);
	hazel_run();
#elif defined(CONFIG_LVGL)
	run_lvgl_test();
#else
	LOG_INF("Smart Watch application ABI service running");
	for (;;) {
		k_sleep(K_FOREVER);
	}
#endif
	return 0;
}
