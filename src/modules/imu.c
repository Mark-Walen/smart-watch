/* SPDX-License-Identifier: Apache-2.0 */
#include <watch/imu.h>
#include <watch/haptics.h>

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>

static const struct device *const imu = DEVICE_DT_GET(DT_NODELABEL(lsm6ds3));
K_MUTEX_DEFINE(imu_lock);
static struct watch_vec3_sample accel_last;
static struct watch_vec3_sample gyro_last;

int watch_imu_init(void)
{
	int ret = device_init(imu);
	return (ret == 0 && device_is_ready(imu)) ? 0 : (ret < 0 ? ret : -ENODEV);
}

static int read_channel(enum sensor_channel channel, struct watch_vec3_sample *sample,
			struct watch_vec3_sample *last)
{
	struct sensor_value value[3];
	int ret;

	if (sample == NULL || !device_is_ready(imu)) {
		return -EINVAL;
	}
	k_mutex_lock(&imu_lock, K_FOREVER);
	ret = sensor_sample_fetch(imu);
	if (ret == 0) {
		ret = sensor_channel_get(imu, channel, value);
	}
	if (ret == 0) {
		sample->timestamp_ms = k_uptime_get();
		sample->x = sensor_value_to_double(&value[0]);
		sample->y = sensor_value_to_double(&value[1]);
		sample->z = sensor_value_to_double(&value[2]);
		if ((last->flags & WATCH_SAMPLE_VALID) == 0) {
			sample->filtered_x = sample->x;
			sample->filtered_y = sample->y;
			sample->filtered_z = sample->z;
		} else {
			/* EMA rejects much of the high-frequency vibration while retaining
			 * a responsive value for the GUI. Raw values remain available.
			 */
			sample->filtered_x = last->filtered_x * 0.75 + sample->x * 0.25;
			sample->filtered_y = last->filtered_y * 0.75 + sample->y * 0.25;
			sample->filtered_z = last->filtered_z * 0.75 + sample->z * 0.25;
		}
		sample->flags = WATCH_SAMPLE_VALID;
		if (watch_haptics_sample_contaminated(sample->timestamp_ms)) {
			sample->flags |= WATCH_SAMPLE_HAPTIC_CONTAMINATED;
		}
		*last = *sample;
	}
	k_mutex_unlock(&imu_lock);
	return ret;
}

int watch_imu_read_accel(struct watch_vec3_sample *sample)
{
	return read_channel(SENSOR_CHAN_ACCEL_XYZ, sample, &accel_last);
}

int watch_imu_read_gyro(struct watch_vec3_sample *sample)
{
	return read_channel(SENSOR_CHAN_GYRO_XYZ, sample, &gyro_last);
}
