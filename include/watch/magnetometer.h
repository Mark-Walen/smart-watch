/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_MAGNETOMETER_H_
#define WATCH_MAGNETOMETER_H_

#include <watch/sample.h>

int watch_magnetometer_init(void);
int watch_magnetometer_read(struct watch_vec3_sample *sample);

#endif
