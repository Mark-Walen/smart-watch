/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/buttons.h>
#include <watch/bringup.h>
#include <watch/speaker.h>

#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(watch_buttons, LOG_LEVEL_INF);
static int64_t key1_pressed_ms;
static bool key1_pressed;
static int64_t key2_pressed_ms;
static bool key2_pressed;

static void button_event(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
	if (event->type != INPUT_EV_KEY ||
	    (event->code != INPUT_KEY_1 && event->code != INPUT_KEY_2)) {
		return;
	}
	if (event->value != 0) {
		if (event->code == INPUT_KEY_1) {
			key1_pressed_ms = k_uptime_get();
			key1_pressed = true;
		} else {
			key2_pressed_ms = k_uptime_get();
			key2_pressed = true;
		}
		return;
	}

	if (event->code == INPUT_KEY_1) {
		if (!key1_pressed) {
			return;
		}
		key1_pressed = false;
		/* The board's independent 10-second reset path remains available and
		 * a long release is not treated as a tap.
		 */
		if (k_uptime_get() - key1_pressed_ms < 10000) {
			int ret = watch_bringup_sensor_snapshot();
			LOG_INF("KEY1 sensor snapshot requested (%d)", ret);
		}
	} else {
		if (!key2_pressed) {
			return;
		}
		key2_pressed = false;
		if (k_uptime_get() - key2_pressed_ms < 10000) {
			int ret = watch_speaker_request_next_diagnostic();
			LOG_INF("KEY2 speaker diagnostic requested (%d)", ret);
		}
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(buttons)), button_event, NULL);

int watch_buttons_init(void)
{
	return device_is_ready(DEVICE_DT_GET(DT_NODELABEL(buttons))) ? 0 : -ENODEV;
}
