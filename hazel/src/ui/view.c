/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hazel_view: one page's content container. Portable (LVGL + hazel_os).
 */
#include <hazel/ui.h>
#include "hazel_os.h"

hazel_view_t *hazel_view_create(lv_obj_t *parent)
{
    hazel_view_t *view = hazel_os_malloc(sizeof(*view));
    if (!view) {
        HAZEL_LOG_ERR("view alloc failed");
        return NULL;
    }
    view->root = lv_obj_create(parent);
    if (!view->root) {
        hazel_os_free(view);
        return NULL;
    }
    lv_obj_remove_style_all(view->root);
    lv_obj_set_size(view->root, LV_PCT(100), LV_PCT(100));
    return view;
}

void hazel_view_destroy(hazel_view_t *view)
{
    if (!view) {
        return;
    }
    if (view->root) {
        lv_obj_delete(view->root);
        view->root = NULL;
    }
    hazel_os_free(view);
}
