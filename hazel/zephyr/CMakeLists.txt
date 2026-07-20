#
# SPDX-License-Identifier: Apache-2.0
#
# Hazel Zephyr backend. Builds the portable hazel_core / hazel_ui (OBJECT libs)
# via the hazel CMake framework (add_subdirectory(../src) - single source of
# truth) plus the Zephyr-specific hazel_os_zephyr.c, linked into one Zephyr
# library `hazel_zephyr` that auto-links into the app. Config comes from Kconfig
# (HAZEL_USE_KCONFIG=ON -> HAZEL_CONF_SKIP -> CONFIG_HAZEL_*).
#
# The hazel_libs umbrella links the OBJECT libs into hazel_zephyr, so the
# portable objects + hazel_os_zephyr.o land in ONE archive and the
# hazel_core -> hazel_os_* dependency resolves within it (Zephyr's link has no
# --start-group, so separate archives would fail - see extension.cmake).
#
# The app does:  add_subdirectory(hazel/zephyr)  then links nothing extra.
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/HazelConfig.cmake)
set(HAZEL_USE_KCONFIG ON CACHE BOOL "Use Kconfig for hazel config" FORCE)

if(CONFIG_HAZEL)

# Portable hazel libs (hazel_core + hazel_ui, OBJECT) + hazel_libs umbrella.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../src hazel_src)

# lvgl is a Zephyr library; expose it through hazel_interface so the hazel
# public headers (which #include <lvgl.h>) compile and link.
target_link_libraries(hazel_interface INTERFACE lvgl)

# Zephyr hazel lib: backend glue + portable OBJECT libs (via hazel_libs).
zephyr_library_named(hazel_zephyr)
zephyr_library_sources(hazel_os_zephyr.c)
target_include_directories(hazel_zephyr
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/../include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(hazel_zephyr PUBLIC hazel_libs)

endif()
