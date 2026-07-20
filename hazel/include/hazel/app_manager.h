/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel AppManager: navigation stack + lifecycle driver + run loop.
 * Fallible calls return 0 on success, negative -errno on failure.
 */
#ifndef HAZEL_APP_MANAGER_H_
#define HAZEL_APP_MANAGER_H_

#include <hazel/app.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise the framework. Call once before hazel_open(). */
int hazel_init(void);

/* Push an app: current frontmost goes BACKGROUND, app launches to ACTIVE. */
int hazel_open(hazel_app_t *app);

/* Pop to the root app (watch face). Returns -EAGAIN if already at root. */
int hazel_home(void);

/* Pop one level. Returns -EAGAIN if only the root app is running. */
int hazel_back(void);

/* Cadence loop: drives lv_task_handler() at a rate set by the frontmost app's
 * state. Never returns. */
void hazel_run(void);

#ifdef __cplusplus
}
#endif

#endif /* HAZEL_APP_MANAGER_H_ */
