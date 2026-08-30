/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_IMU_H_
#define WATCH_IMU_H_

#include <watch/sample.h>

int watch_imu_init(void);
int watch_imu_read_accel(struct watch_vec3_sample *sample);
int watch_imu_read_gyro(struct watch_vec3_sample *sample);

#endif
