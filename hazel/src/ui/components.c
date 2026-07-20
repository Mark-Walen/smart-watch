/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hazel_components: minimal Phase-1 widget factories, pre-styled for the
 * 240x284 watch. Portable (LVGL + hazel_os).
 */
#include <hazel/ui.h>
#include "hazel_os.h"

#include <string.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

/* Minimal named-style table (font + text colour). The full DSL Stylesheet
 * mechanism layers on later. */
typedef struct {
    const char     *name;
    const lv_font_t *font;
    uint32_t        color_hex;
} style_entry_t;

static const style_entry_t style_table[] = {
    { "title",   &lv_font_montserrat_22, 0xFFFFFF },
    { "body",    &lv_font_montserrat_16, 0xCFCFCF },
    { "caption", &lv_font_montserrat_12, 0x8C8C8C },
};

static const style_entry_t *find_style(const char *name)
{
    if (!name) {
        return NULL;
    }
    for (int i = 0; i < (int)ARRAY_SIZE(style_table); i++) {
        if (strcmp(name, style_table[i].name) == 0) {
            return &style_table[i];
        }
    }
    return NULL;
}

lv_obj_t *hazel_label_create(lv_obj_t *parent, const char *text, const char *style)
{
    lv_obj_t *lbl = lv_label_create(parent);
    if (!lbl) {
        return NULL;
    }
    lv_label_set_text(lbl, text ? text : "");

    const lv_font_t *font = &lv_font_montserrat_16;
    uint32_t color = 0xCFCFCF;
    const style_entry_t *s = find_style(style);
    if (s) {
        font = s->font;
        color = s->color_hex;
    }
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), 0);
    return lbl;
}

lv_obj_t *hazel_button_create(lv_obj_t *parent, const char *icon,
                              void (*on_click)(lv_event_t *e), const char *style)
{
    (void)style;

    lv_obj_t *btn = lv_button_create(parent);
    if (!btn) {
        return NULL;
    }
    lv_obj_set_size(btn, 44, 44);   /* min touch target */

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, icon ? icon : "?");
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);

    if (on_click) {
        lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, NULL);
    }
    return btn;
}

lv_obj_t *hazel_row_create(lv_obj_t *parent, const char *style)
{
    (void)style;

    lv_obj_t *row = lv_obj_create(parent);
    if (!row) {
        return NULL;
    }
    lv_obj_remove_style_all(row);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 24, 0);   /* gap between children */
    return row;
}
