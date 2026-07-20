/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel UI: view (page content), components (watch widgets), binding.
 */
#ifndef HAZEL_UI_H_
#define HAZEL_UI_H_

#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A page's content container. */
typedef struct {
    lv_obj_t *root;
} hazel_view_t;

hazel_view_t *hazel_view_create(lv_obj_t *parent);
void hazel_view_destroy(hazel_view_t *view);

/* Component factories. `style` names a stylesheet entry (NULL = defaults).
 * Return the created LVGL widget, or NULL on failure. */
lv_obj_t *hazel_label_create(lv_obj_t *parent, const char *text, const char *style);
lv_obj_t *hazel_button_create(lv_obj_t *parent, const char *icon,
                              void (*on_click)(lv_event_t *e), const char *style);
lv_obj_t *hazel_row_create(lv_obj_t *parent, const char *style);

/* Bind a label's text to an lv_subject_t. fmt is a printf format or NULL.
 * Returns 0 / -EINVAL. */
int hazel_bind_text(lv_obj_t *label, lv_subject_t *subject, const char *fmt);

#ifdef __cplusplus
}
#endif

#endif /* HAZEL_UI_H_ */
