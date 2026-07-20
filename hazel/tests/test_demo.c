/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Visual smoke test: launches the portable demo_app in the hazel sim window.
 * If the window opens and the lifecycle logs reach 'demo' ->ACTIVE, then hazel
 * init + navigation + lifecycle + components + the LVGL SDL driver all work
 * end to end. Mouse acts as touch; click A/B to exercise input.
 */
#include <hazel/hazel.h>
#include <hazel/sim.h>

extern hazel_app_t demo_app;

int main(void)
{
    return hazel_sim_main(&demo_app);
}
