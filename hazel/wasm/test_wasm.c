/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * WASM external-app PoC test. Loads app.wasm (compiled from app.wat) as a
 * hazel app and runs it in the sim. Verifies the load -> host-imports ->
 * lifecycle -> click-callback path with a real WASM sandbox. Tap the button
 * in the window to fire the module's on_click.
 */
#include <hazel/hazel.h>
#include <hazel/sim.h>
#include <hazel/wasm.h>

#ifndef HAZEL_WASM_APP_PATH
#error "HAZEL_WASM_APP_PATH must be defined (path to app.wasm)"
#endif

int main(void)
{
    hazel_app_t *app = hazel_wasm_app_load(HAZEL_WASM_APP_PATH, "wasm");
    if (!app) {
        return 1;
    }
    return hazel_sim_main(app);
}
