/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel PC simulator entry. LVGL SDL driver (MinGW + SDL2) + hazel bootstrap.
 * Mouse acts as touch. This is the fast PC dev/test loop.
 */
#include <lvgl.h>
#include <hazel/hazel.h>

int hazel_sim_main(hazel_app_t *hazel_app)
{
    lv_init();
    lv_sdl_window_create(240, 284);   /* SDL window + LVGL display */
    lv_sdl_mouse_create();            /* mouse as pointer input */
    lv_sdl_keyboard_create();         /* keyboard (unused for now) */

    hazel_init();
    hazel_open(hazel_app);
    hazel_run();                      /* never returns: lv_task_handler loop */

    return 0;
}
