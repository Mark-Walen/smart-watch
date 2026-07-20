/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel AppManager: navigation stack, lifecycle state machine, and rendering
 * cadence. Portable (LVGL + hazel_os only). See docs/hazel-watch/app-lifecycle.md.
 */
#include <hazel/app.h>
#include <hazel/app_manager.h>
#include <hazel/hazel_conf.h>
#include "hazel_os.h"

#include <errno.h>

static hazel_app_t *nav_stack[HAZEL_NAV_MAX];
static int nav_top = -1;                 /* index of frontmost; -1 = empty */

static const char *state_name(hazel_app_state_t s)
{
    switch (s) {
    case HAZEL_STATE_NOT_RUNNING: return "NOT_RUNNING";
    case HAZEL_STATE_INACTIVE:    return "INACTIVE";
    case HAZEL_STATE_ACTIVE:      return "ACTIVE";
    case HAZEL_STATE_BACKGROUND:  return "BACKGROUND";
    case HAZEL_STATE_SUSPENDED:   return "SUSPENDED";
    }
    return "?";
}

static inline hazel_app_t *frontmost(void)
{
    return nav_top >= 0 ? nav_stack[nav_top] : NULL;
}

static void call(hazel_app_t *app, void (*cb)(hazel_app_t *))
{
    if (cb) {
        cb(app);
    }
}

/* (B) ACTIVE -> INACTIVE */
static void resign_active(hazel_app_t *app)
{
    if (app->state == HAZEL_STATE_ACTIVE) {
        call(app, app->delegate->on_will_resign_active);
        app->state = HAZEL_STATE_INACTIVE;
        HAZEL_LOG_INF("'%s' ACTIVE->INACTIVE", app->id);
    }
}

/* (C) * -> BACKGROUND: resign first if ACTIVE, then background + destroy screen. */
static void enter_background(hazel_app_t *app)
{
    resign_active(app);
    if (app->state == HAZEL_STATE_BACKGROUND) {
        return;
    }
    call(app, app->delegate->on_did_enter_background);
    if (app->root) {
        lv_obj_delete(app->root);
        app->root = NULL;
    }
    app->state = HAZEL_STATE_BACKGROUND;
    HAZEL_LOG_INF("'%s' ->BACKGROUND (screen destroyed)", app->id);
}

/* Launch / return to ACTIVE.
 * (A) if NOT_RUNNING: on_create first (builds root).
 * (C') on_will_enter_foreground (rebuilds root from BACKGROUND), load screen.
 * (B') on_did_become_active. */
static void become_active(hazel_app_t *app)
{
    if (app->state == HAZEL_STATE_NOT_RUNNING) {
        call(app, app->delegate->on_create);
        app->state = HAZEL_STATE_INACTIVE;
        HAZEL_LOG_INF("'%s' on_create", app->id);
    }
    call(app, app->delegate->on_will_enter_foreground);
    app->state = HAZEL_STATE_INACTIVE;

    if (app->root) {
        lv_screen_load(app->root);
    } else {
        HAZEL_LOG_WRN("'%s' has no root screen after foreground", app->id);
    }

    call(app, app->delegate->on_did_become_active);
    app->state = HAZEL_STATE_ACTIVE;
    HAZEL_LOG_INF("'%s' ->ACTIVE", app->id);
    (void)state_name;
}

int hazel_init(void)
{
    nav_top = -1;
    HAZEL_LOG_INF("hazel init");
    return 0;
}

int hazel_open(hazel_app_t *app)
{
    if (!app || !app->delegate) {
        HAZEL_LOG_ERR("hazel_open: invalid app");
        return -EINVAL;
    }
    if (frontmost() == app) {
        return 0;  /* already frontmost */
    }
    if (frontmost()) {
        enter_background(frontmost());
    }
    if (nav_top + 1 >= HAZEL_NAV_MAX) {
        HAZEL_LOG_ERR("nav stack full");
        return -ENOMEM;
    }
    nav_stack[++nav_top] = app;
    become_active(app);
    return 0;
}

int hazel_home(void)
{
    if (nav_top <= 0) {
        return -EAGAIN;  /* already at root / empty */
    }
    while (nav_top > 0) {
        enter_background(nav_stack[nav_top]);
        nav_top--;
    }
    become_active(nav_stack[0]);
    return 0;
}

int hazel_back(void)
{
    if (nav_top <= 0) {
        return -EAGAIN;
    }
    enter_background(nav_stack[nav_top]);
    nav_top--;
    become_active(nav_stack[nav_top]);
    return 0;
}

void hazel_run(void)
{
    while (1) {
        hazel_app_t *f = frontmost();
        uint32_t sleep_ms = lv_timer_handler();

        if (f && f->state == HAZEL_STATE_ACTIVE) {
            if (sleep_ms > 5) {
                sleep_ms = 5;          /* <= ~200 Hz poll / 30 fps render cap */
            }
        } else {
            if (sleep_ms > 1000) {
                sleep_ms = 1000;       /* INACTIVE/BACKGROUND: ~1 fps */
            }
        }
        hazel_os_sleep_ms(sleep_ms ? sleep_ms : 1);
    }
}
