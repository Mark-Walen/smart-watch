/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/magnetometer.h>
#include <watch/haptics.h>

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>

static const struct device *const magnetometer = DEVICE_DT_GET(DT_NODELABEL(mmc5603));
K_MUTEX_DEFINE(magnetometer_lock);
static struct watch_vec3_sample last_sample;

int watch_magnetometer_init(void)
{
	int ret = device_init(magnetometer);
	return (ret == 0 && device_is_ready(magnetometer)) ? 0 : (ret < 0 ? ret : -ENODEV);
}

int watch_magnetometer_read(struct watch_vec3_sample *sample)
{
	struct sensor_value value[3];
	int ret;

	if (sample == NULL || !device_is_ready(magnetometer)) {
		return -EINVAL;
	}
	k_mutex_lock(&magnetometer_lock, K_FOREVER);
	ret = sensor_sample_fetch(magnetometer);
	if (ret == 0) {
		ret = sensor_channel_get(magnetometer, SENSOR_CHAN_MAGN_XYZ, value);
	}
	if (ret == 0) {
		sample->timestamp_ms = k_uptime_get();
		sample->x = sensor_value_to_double(&value[0]);
		sample->y = sensor_value_to_double(&value[1]);
		sample->z = sensor_value_to_double(&value[2]);
		if ((last_sample.flags & WATCH_SAMPLE_VALID) == 0) {
			sample->filtered_x = sample->x;
			sample->filtered_y = sample->y;
			sample->filtered_z = sample->z;
		} else {
			sample->filtered_x = last_sample.filtered_x * 0.875 + sample->x * 0.125;
			sample->filtered_y = last_sample.filtered_y * 0.875 + sample->y * 0.125;
			sample->filtered_z = last_sample.filtered_z * 0.875 + sample->z * 0.125;
		}
		sample->flags = WATCH_SAMPLE_VALID;
		if (watch_haptics_sample_contaminated(sample->timestamp_ms)) {
			sample->flags |= WATCH_SAMPLE_HAPTIC_CONTAMINATED;
		}
		last_sample = *sample;
	}
	k_mutex_unlock(&magnetometer_lock);
	return ret;
}
