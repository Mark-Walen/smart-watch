/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/light.h>
#include <watch/sample.h>

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>

static const struct device *const light = DEVICE_DT_GET(DT_NODELABEL(ltr303));
K_MUTEX_DEFINE(light_lock);

int watch_light_init(void)
{
	int ret = device_init(light);
	return (ret == 0 && device_is_ready(light)) ? 0 : (ret < 0 ? ret : -ENODEV);
}

int watch_light_read(struct watch_light_sample *sample)
{
	struct sensor_value value;
	int ret;

	if (sample == NULL || !device_is_ready(light)) {
		return -EINVAL;
	}
	k_mutex_lock(&light_lock, K_FOREVER);
	ret = sensor_sample_fetch_chan(light, SENSOR_CHAN_LIGHT);
	if (ret == 0) {
		ret = sensor_channel_get(light, SENSOR_CHAN_LIGHT, &value);
	}
	if (ret == 0) {
		sample->timestamp_ms = k_uptime_get();
		sample->lux = sensor_value_to_double(&value);
		sample->flags = WATCH_SAMPLE_VALID;
	}
	k_mutex_unlock(&light_lock);
	return ret;
}
