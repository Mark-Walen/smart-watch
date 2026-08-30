/* SPDX-License-Identifier: Apache-2.0 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#if defined(CONFIG_BOARD_SF32LB52_DEVKIT_NANO)
#include <watch/aec.h>
#include <watch/buttons.h>
#include <watch/haptics.h>
#include <watch/imu.h>
#include <watch/light.h>
#include <watch/magnetometer.h>
#include <watch/network.h>
#include <watch/recorder.h>
#include <watch/storage.h>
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
	int aec_ret = watch_aec_init();
	int haptic_ret = watch_haptics_init();
	int storage_ret = watch_storage_init();
	int storage_test_ret = storage_ret == 0 ? watch_storage_self_test() : storage_ret;
	int imu_ret = watch_imu_init();
	int mag_ret = watch_magnetometer_init();
	int light_ret = watch_light_init();
	int recorder_ret = storage_test_ret == 0 ? watch_recorder_init() : storage_test_ret;
	int buttons_ret = watch_buttons_init();
	int network_ret = watch_network_init();

	LOG_INF("Module ABI ready: aec=%d haptic=%d sd=%d test=%d imu=%d mag=%d light=%d mic=%d key=%d network=%d",
		aec_ret, haptic_ret, storage_ret, storage_test_ret, imu_ret, mag_ret, light_ret,
		recorder_ret, buttons_ret, network_ret);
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
