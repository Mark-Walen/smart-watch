/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Demo app: a single screen built with hazel_components. Portable (hazel API +
 * LVGL only), so it runs identically on the Zephyr/ESP32 backend and the PC sim.
 * Tapping a button updates the body label - proves input + lifecycle + components.
 */
#include <hazel/hazel.h>

#include <stdio.h>

static lv_obj_t *body_label;
static int click_count;

static void on_btn_click(lv_event_t *e)
{
    (void)e;
    click_count++;
    char buf[32];
    snprintf(buf, sizeof(buf), "Clicked %d", click_count);
    lv_label_set_text(body_label, buf);
}

/* Build (or rebuild) the app's screen onto app->root. */
static void build_screen(hazel_app_t *app)
{
    app->root = lv_obj_create(NULL);   /* a new screen */
    lv_obj_remove_style_all(app->root);
    lv_obj_set_style_bg_color(app->root, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(app->root, LV_OPA_COVER, 0);
    lv_obj_set_size(app->root, LV_PCT(100), LV_PCT(100));

    lv_obj_t *title = hazel_label_create(app->root, "Hazel", "title");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    body_label = hazel_label_create(app->root, "Hello, watch", "body");
    lv_obj_align(body_label, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *row = hazel_row_create(app->root, NULL);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, -40);
    hazel_button_create(row, "A", on_btn_click, NULL);
    hazel_button_create(row, "B", on_btn_click, NULL);
}

static void demo_on_create(hazel_app_t *app)
{
    build_screen(app);
}

static void demo_on_will_enter_foreground(hazel_app_t *app)
{
    if (!app->root) {
        build_screen(app);   /* rebuild after BACKGROUND destroyed it */
    }
}

static void demo_on_did_become_active(hazel_app_t *app) { (void)app; }
static void demo_on_will_resign_active(hazel_app_t *app) { (void)app; }
static void demo_on_did_enter_background(hazel_app_t *app) { (void)app; }
static void demo_on_terminate(hazel_app_t *app) { (void)app; }

static const hazel_app_delegate_t demo_delegate = {
    .on_create = demo_on_create,
    .on_will_enter_foreground = demo_on_will_enter_foreground,
    .on_did_become_active = demo_on_did_become_active,
    .on_will_resign_active = demo_on_will_resign_active,
    .on_did_enter_background = demo_on_did_enter_background,
    .on_terminate = demo_on_terminate,
};

hazel_app_t demo_app = {
    .id = "demo",
    .delegate = &demo_delegate,
    .state = HAZEL_STATE_NOT_RUNNING,
    .root = NULL,
    .user_ctx = NULL,
};
