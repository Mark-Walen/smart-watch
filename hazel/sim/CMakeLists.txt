# SPDX-License-Identifier: Apache-2.0
#
# hazel_sim: PC sim backend library - the hazel_os implementation plus the
# hazel_sim_main() launcher (LVGL SDL window + hazel run loop) that tests call.
# Built via the hazel CMake framework; add_subdirectory'd by hazel/CMakeLists.txt
# when HAZEL_BUILD_SIM=ON.
hazel_library_named(hazel_sim)
hazel_library_sources(hazel_sim
    hazel_os_sim.c
    hazel_sim.c
)
# <hazel/hazel.h> + <lvgl.h> (via hazel_interface -> lvgl); the hazel_core/ui
# symbols (hazel_init/open/run, etc.); src/ for the internal "hazel_os.h".
hazel_library_link_libraries(hazel_interface hazel_core hazel_ui)
hazel_library_include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../src)
