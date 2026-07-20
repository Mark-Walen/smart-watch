/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Smart Watch - main entry (Zephyr/ESP32). Launches the Hazel framework and
 * the demo app.
 */
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/logging/log.h>

#include <hazel/hazel.h>

LOG_MODULE_REGISTER(smart_watch, LOG_LEVEL_INF);

extern hazel_app_t demo_app;

int main(void)
{
    const struct device *display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    if (!device_is_ready(display_dev)) {
        LOG_ERR("Display device not ready");
        return 0;
    }
    LOG_INF("Smart Watch starting (Hazel)");

    display_blanking_off(display_dev);
    hazel_init();
    hazel_open(&demo_app);
    hazel_run();   /* never returns: drives lv_task_handler() per frontmost state */

    return 0;
}
