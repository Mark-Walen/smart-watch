/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/buttons.h>
#include <watch/recorder.h>

#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(watch_buttons, LOG_LEVEL_INF);
static int64_t key1_pressed_ms;
static bool key1_pressed;

static void button_event(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);
	if (event->type != INPUT_EV_KEY || event->code != INPUT_KEY_1) {
		return;
	}
	if (event->value != 0) {
		key1_pressed_ms = k_uptime_get();
		key1_pressed = true;
		return;
	}
	if (!key1_pressed) {
		return;
	}
	key1_pressed = false;
	/* A short release toggles recording. The board's independent 10-second
	 * reset path remains available and a long release is not treated as a tap.
	 */
	if (k_uptime_get() - key1_pressed_ms < 10000) {
		int ret = watch_recorder_toggle();
		LOG_INF("KEY1 recording toggle requested (%d)", ret);
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(buttons)), button_event, NULL);

int watch_buttons_init(void)
{
	return device_is_ready(DEVICE_DT_GET(DT_NODELABEL(buttons))) ? 0 : -ENODEV;
}
