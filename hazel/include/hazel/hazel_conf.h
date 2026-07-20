/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Hazel configuration. Analogous to LVGL's lv_conf.h.
 *
 * - Kconfig builds (e.g. Zephyr): HAZEL_CONF_SKIP is defined (by the
 *   HAZEL_USE_KCONFIG CMake option) and CONFIG_HAZEL_* arrive from autoconf.h.
 *   The #ifdef HAZEL_CONF_SKIP block maps them (with defaults) to HAZEL_*.
 * - Non-Kconfig builds (PC sim): edit the values in the #else block.
 */
#ifndef HAZEL_CONF_H
#define HAZEL_CONF_H

#ifdef HAZEL_CONF_SKIP
  /* ---- Kconfig mode: CONFIG_HAZEL_* from <autoconf.h> ---- */
  #ifndef CONFIG_HAZEL_NAV_MAX
    #define CONFIG_HAZEL_NAV_MAX 8
  #endif
  #define HAZEL_NAV_MAX CONFIG_HAZEL_NAV_MAX
#else
  /* ---- Non-Kconfig config (PC sim): edit these ---- */

  /** Max depth of the app navigation stack (hazel_open push / hazel_home pop). */
  #define HAZEL_NAV_MAX 8
#endif

#endif /* HAZEL_CONF_H */
