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
#endif

LOG_MODULE_REGISTER(smart_watch, LOG_LEVEL_INF);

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
#else
	LOG_INF("Smart Watch application ABI service running");
	for (;;) {
		k_sleep(K_FOREVER);
	}
#endif
	return 0;
}
