/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WATCH_HAPTICS_H_
#define WATCH_HAPTICS_H_

#include <stdbool.h>
#include <stdint.h>

int watch_haptics_init(void);
int watch_haptics_start(uint16_t strength_permille);
int watch_haptics_stop(void);
bool watch_haptics_is_active(void);
bool watch_haptics_sample_contaminated(int64_t timestamp_ms);

#endif
