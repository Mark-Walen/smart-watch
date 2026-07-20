/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hazel_binding: reactive bindings over LVGL's lv_observer (LV_USE_OBSERVER).
 * Minimal for now: bind a label's text to an lv_subject_t.
 */
#include <hazel/ui.h>
#include "hazel_os.h"

#include <errno.h>

int hazel_bind_text(lv_obj_t *label, lv_subject_t *subject, const char *fmt)
{
    if (!label || !subject) {
        HAZEL_LOG_WRN("hazel_bind_text: null arg");
        return -EINVAL;
    }
    lv_label_bind_text(label, subject, fmt);
    return 0;
}
