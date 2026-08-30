/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel WASM external-app runtime (PoC, sim-only). Wires a .wasm module into a
 * hazel_app_t via wasm3:
 *   - host imports (the "hazel" module) expose a handle-based ABI: objects are
 *     i32 handles into a host table, strings are offsets into the module's
 *     linear memory (which the host reads via wasm3's _mem).
 *   - the app delegate forwards on_create -> the module's on_create(root_h);
 *     button taps dispatch to the module's named click export.
 *
 * This proves the Phase 2e architecture (load -> host imports -> lifecycle ->
 * event callback) with a real hard sandbox (WASM linear memory isolation).
 */
#include <hazel/hazel.h>
#include <hazel/wasm.h>

#include <wasm3.h>

#include <stdio.h>
#include <stdlib.h>

/* ---- handle table: i32 handle <-> lv_obj_t* ---- */
#define HZ_MAX_HANDLES 64
static lv_obj_t *g_handles[HZ_MAX_HANDLES];

static uint32_t hz_handle_put(lv_obj_t *obj)
{
    if (!obj) {
        return 0;
    }
    for (int i = 1; i < HZ_MAX_HANDLES; i++) {
        if (!g_handles[i]) {
            g_handles[i] = obj;
            return (uint32_t)i;
        }
    }
    return 0;
}

static lv_obj_t *hz_handle_get(uint32_t h)
{
    if (h == 0 || h >= HZ_MAX_HANDLES) {
        return NULL;
    }
    return g_handles[h];
}

/* ---- click callback table: button lv_obj_t* -> WASM export ---- */
#define HZ_MAX_CLICKS 32
typedef struct {
    lv_obj_t     *btn;
    IM3Function   cb;
} hz_click_t;
static hz_click_t g_clicks[HZ_MAX_CLICKS];

/* LVGL click handler: look up the button's registered WASM cb and call it. */
static void hz_click_dispatch(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    for (int i = 0; i < HZ_MAX_CLICKS; i++) {
        if (g_clicks[i].btn == btn && g_clicks[i].cb) {
            m3_CallV(g_clicks[i].cb);
            return;
        }
    }
}

/* ---- per-app WASM context ---- */
typedef struct {
    IM3Environment env;
    IM3Runtime      rt;
    IM3Function     on_create;
} hz_wasm_ctx_t;

/* ---- host imports: the handle-based hazel ABI ----
 * m3ApiRawFunction(NAME) expands to `const void * NAME(IM3Runtime runtime,
 * IM3ImportContext _ctx, uint64_t* _sp, void* _mem)`. Return-slot macros must
 * come before arg macros (return slots are first on _sp). _mem is the module
 * linear memory base, used to read strings the module passes by offset. */

/* log(level_off, msg_off) */
m3ApiRawFunction(hz_log)
{
    m3ApiGetArg(uint32_t, level_off);
    m3ApiGetArg(uint32_t, msg_off);
    const char *level = (const char *)_mem + level_off;
    const char *msg   = (const char *)_mem + msg_off;
    printf("[hazel-wasm][%s] %s\n", level, msg);
    fflush(stdout);
    m3ApiSuccess();
}

/* label_create(parent_h, text_off, style_off) -> handle */
m3ApiRawFunction(hz_label_create)
{
    m3ApiReturnType(uint32_t);
    m3ApiGetArg(uint32_t, parent_h);
    m3ApiGetArg(uint32_t, text_off);
    m3ApiGetArg(uint32_t, style_off);
    lv_obj_t   *parent = hz_handle_get(parent_h);
    const char *text   = (const char *)_mem + text_off;
    const char *style  = (const char *)_mem + style_off;
    m3ApiReturn(hz_handle_put(hazel_label_create(parent, text, style)));
}

/* row_create(parent_h, style_off) -> handle */
m3ApiRawFunction(hz_row_create)
{
    m3ApiReturnType(uint32_t);
    m3ApiGetArg(uint32_t, parent_h);
    m3ApiGetArg(uint32_t, style_off);
    lv_obj_t   *parent = hz_handle_get(parent_h);
    const char *style  = (const char *)_mem + style_off;
    m3ApiReturn(hz_handle_put(hazel_row_create(parent, style)));
}

/* button_create(parent_h, icon_off, cb_name_off, style_off) -> handle.
 * cb_name is the name of a WASM export to invoke on click. */
m3ApiRawFunction(hz_button_create)
{
    m3ApiReturnType(uint32_t);
    m3ApiGetArg(uint32_t, parent_h);
    m3ApiGetArg(uint32_t, icon_off);
    m3ApiGetArg(uint32_t, cb_name_off);
    m3ApiGetArg(uint32_t, style_off);
    (void)style_off;
    lv_obj_t   *parent = hz_handle_get(parent_h);
    const char *icon   = (const char *)_mem + icon_off;
    const char *cb_name = (const char *)_mem + cb_name_off;

    IM3Function cb = NULL;
    if (cb_name) {
        m3_FindFunction(&cb, runtime, cb_name);
    }
    lv_obj_t *btn = hazel_button_create(parent, icon,
                                        cb ? hz_click_dispatch : NULL, NULL);
    if (cb && btn) {
        for (int i = 0; i < HZ_MAX_CLICKS; i++) {
            if (!g_clicks[i].btn) {
                g_clicks[i].btn = btn;
                g_clicks[i].cb  = cb;
                break;
            }
        }
    }
    m3ApiReturn(hz_handle_put(btn));
}

/* ---- app delegate: forward to the module ---- */
static void hz_wasm_build(hazel_app_t *app)
{
    hz_wasm_ctx_t *ctx = app->user_ctx;
    app->root = lv_obj_create(NULL);
    lv_obj_remove_style_all(app->root);
    lv_obj_set_style_bg_color(app->root, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(app->root, LV_OPA_COVER, 0);
    lv_obj_set_size(app->root, LV_PCT(100), LV_PCT(100));

    uint32_t root_h = hz_handle_put(app->root);
    if (ctx->on_create) {
        M3Result r = m3_CallV(ctx->on_create, root_h);
        if (r) {
            printf("[hazel-wasm] on_create failed: %s\n", r);
        }
    }
}

static void hz_wasm_on_create(hazel_app_t *app)
{
    hz_wasm_build(app);
}

static void hz_wasm_on_will_enter_foreground(hazel_app_t *app)
{
    if (!app->root) {
        hz_wasm_build(app);   /* rebuild after BACKGROUND destroyed the screen */
    }
}

static void hz_wasm_nop(hazel_app_t *app) { (void)app; }

static const hazel_app_delegate_t hz_wasm_delegate = {
    .on_create = hz_wasm_on_create,
    .on_will_enter_foreground = hz_wasm_on_will_enter_foreground,
    .on_did_become_active = hz_wasm_nop,
    .on_will_resign_active = hz_wasm_nop,
    .on_did_enter_background = hz_wasm_nop,
    .on_terminate = hz_wasm_nop,
};

/* ---- loader ---- */
hazel_app_t *hazel_wasm_app_load(const char *wasm_path, const char *app_id)
{
    FILE *f = fopen(wasm_path, "rb");
    if (!f) {
        printf("[hazel-wasm] cannot open %s\n", wasm_path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        printf("[hazel-wasm] read failed\n");
        fclose(f);
        free(buf);
        return NULL;
    }
    fclose(f);

    hz_wasm_ctx_t *ctx = calloc(1, sizeof(*ctx));
    ctx->env = m3_NewEnvironment();
    ctx->rt  = m3_NewRuntime(ctx->env, 64 * 1024, NULL);

    IM3Module module = NULL;
    M3Result r = m3_ParseModule(ctx->env, &module, buf, (uint32_t)sz);
    if (r) {
        printf("[hazel-wasm] parse: %s\n", r);
        return NULL;
    }

    /* wasm3 order: parse -> load -> link imports -> find exports. */
    r = m3_LoadModule(ctx->rt, module);
    if (r) {
        printf("[hazel-wasm] load: %s\n", r);
        return NULL;
    }

    m3_LinkRawFunction(module, "hazel", "log",           "v(ii)",    &hz_log);
    m3_LinkRawFunction(module, "hazel", "label_create",  "i(iii)",   &hz_label_create);
    m3_LinkRawFunction(module, "hazel", "row_create",    "i(ii)",    &hz_row_create);
    m3_LinkRawFunction(module, "hazel", "button_create", "i(iiii)",  &hz_button_create);

    r = m3_FindFunction(&ctx->on_create, ctx->rt, "on_create");
    if (r || !ctx->on_create) {
        printf("[hazel-wasm] on_create not found: %s\n", r ? r : "(no error)");
        return NULL;
    }

    hazel_app_t *app = calloc(1, sizeof(*app));
    app->id = app_id ? app_id : "wasm";
    app->delegate = &hz_wasm_delegate;
    app->state = HAZEL_STATE_NOT_RUNNING;
    app->user_ctx = ctx;
    return app;
}
