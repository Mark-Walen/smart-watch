/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel app lifecycle types (portable). See docs/hazel-watch/app-lifecycle.md.
 */
#ifndef HAZEL_APP_H_
#define HAZEL_APP_H_

#include <stdbool.h>
#include <stdint.h>
#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HAZEL_STATE_NOT_RUNNING = 0,
    HAZEL_STATE_INACTIVE,
    HAZEL_STATE_ACTIVE,
    HAZEL_STATE_BACKGROUND,
    HAZEL_STATE_SUSPENDED,   /* reserved; not triggered in this slice */
} hazel_app_state_t;

struct hazel_app;

typedef struct {
    void (*on_create)(struct hazel_app *app);
    void (*on_will_enter_foreground)(struct hazel_app *app);
    void (*on_did_become_active)(struct hazel_app *app);
    void (*on_will_resign_active)(struct hazel_app *app);
    void (*on_did_enter_background)(struct hazel_app *app);
    void (*on_terminate)(struct hazel_app *app);
} hazel_app_delegate_t;

typedef struct hazel_app {
    const char                 *id;
    const hazel_app_delegate_t *delegate;
    hazel_app_state_t           state;
    lv_obj_t                   *root;      /* app's LVGL screen; NULL when background */
    void                       *user_ctx;  /* app-private retained state */
    void                       *_priv;     /* framework-private (AppManager) */
} hazel_app_t;

#ifdef __cplusplus
}
#endif

#endif /* HAZEL_APP_H_ */
