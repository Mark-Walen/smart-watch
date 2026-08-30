/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/haptics.h>

#include <errno.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#define HAPTIC_SETTLE_MS 150
static atomic_t haptic_active;
static int64_t haptic_stopped_ms = INT64_MIN / 2;

int watch_haptics_init(void)
{
	/* PA41 is pin 9 in the PA32..PA44 controller.  Reassert low even
	 * though the devicetree GPIO hog already establishes the boot state.
	 */
	if (!device_is_ready(DEVICE_DT_GET(DT_NODELABEL(gpioa_32_44)))) {
		return -ENODEV;
	}
	int ret = gpio_pin_configure(DEVICE_DT_GET(DT_NODELABEL(gpioa_32_44)), 9,
				     GPIO_OUTPUT_INACTIVE);
	atomic_clear(&haptic_active);
	return ret;
}

int watch_haptics_start(uint16_t strength_permille)
{
	if (strength_permille == 0) {
		return watch_haptics_stop();
	}
	atomic_set(&haptic_active, 1);
	return gpio_pin_set(DEVICE_DT_GET(DT_NODELABEL(gpioa_32_44)), 9, 1);
}

int watch_haptics_stop(void)
{
	int ret = gpio_pin_set(DEVICE_DT_GET(DT_NODELABEL(gpioa_32_44)), 9, 0);
	atomic_clear(&haptic_active);
	haptic_stopped_ms = k_uptime_get();
	return ret;
}

bool watch_haptics_is_active(void)
{
	return atomic_get(&haptic_active) != 0;
}

bool watch_haptics_sample_contaminated(int64_t timestamp_ms)
{
	return watch_haptics_is_active() || timestamp_ms - haptic_stopped_ms < HAPTIC_SETTLE_MS;
}
