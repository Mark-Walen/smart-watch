/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel WASM external-app loader (PoC). Loads a .wasm module as a hazel app:
 * the module's on_create(root_handle) builds the page via handle-based host
 * imports (the WASM ABI), and the module's exported handlers are invoked on
 * events (e.g. on_click on a button tap). See hazel/wasm/app.wat for the
 * contract, and docs/plan/hazel-phase2-roadmap.md (Phase 2e) for the design.
 */
#ifndef HAZEL_WASM_H_
#define HAZEL_WASM_H_

#include <hazel/hazel.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Load a WASM external app from a .wasm file. Returns a heap-allocated
 * hazel_app_t whose delegate is backed by the module's on_create etc., or
 * NULL on error (parse/load failure, missing on_create).
 */
hazel_app_t *hazel_wasm_app_load(const char *wasm_path, const char *app_id);

#ifdef __cplusplus
}
#endif

#endif /* HAZEL_WASM_H_ */
