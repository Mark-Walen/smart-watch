# SPDX-License-Identifier: Apache-2.0
#
# Hazel - top-level CMake entry for the PC simulator. Builds the portable
# hazel_core / hazel_ui libraries and the hazel_sim backend through the hazel
# CMake framework (cmake/HazelConfig.cmake + extension.cmake), then the tests
# under hazel/tests/. There is no main() in the libraries - each test supplies
# its own.
#
# Build (Ninja + MinGW, from repo root):
#   cmake -B build_hazel -S hazel -G Ninja \
#       -DCMAKE_C_COMPILER=D:/env/mingw64/bin/gcc.exe \
#       -DSDL2_DIR=D:/env/SDL2-2.30.0/cmake \
#       -DHAZEL_BUILD_SIM=ON
#   cmake --build build_hazel
#   ./hazel/sim/bin/test_demo.exe   # or: cmake --build build_hazel --target run_test_demo
#
# For the Zephyr/ESP32 build, this file is not used - the app's CMakeLists does
# add_subdirectory(hazel/zephyr) directly. hazel_library_named creates OBJECT
# libs (not STATIC), so there's no archive link cycle and no --start-group needed.
cmake_minimum_required(VERSION 3.12)
project(hazel C CXX)

set(CMAKE_C_STANDARD 99)   # C99 - lvgl officially supports C99 and above
set(CMAKE_CXX_STANDARD 17) # C++17 - thorvg is C++
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Bring in the hazel CMake framework: hazel_* macros, hazel_interface, version,
# and options (HAZEL_BUILD_SIM, HAZEL_BUILD_TESTS).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/HazelConfig.cmake)

if(NOT HAZEL_BUILD_SIM)
    message(FATAL_ERROR
        "hazel/CMakeLists.txt is the PC sim entry; configure with -DHAZEL_BUILD_SIM=ON.\n"
        "For the Zephyr/ESP32 build, use the app CMakeLists (add_subdirectory(hazel/zephyr)).")
endif()

# Test executables land next to SDL2.dll (see gotcha below).
set(EXECUTABLE_OUTPUT_PATH ${CMAKE_CURRENT_SOURCE_DIR}/sim/bin)

# ---- LVGL ----
set(LVGL_DIR "D:/env/lvgl" CACHE PATH "LVGL source tree")
if(NOT EXISTS "${LVGL_DIR}/lvgl.h")
    message(FATAL_ERROR "LVGL not found at LVGL_DIR=${LVGL_DIR} (needs lvgl.h)")
endif()
# lv_conf.h lives in hazel/sim/; point LVGL at it explicitly (CMAKE_SOURCE_DIR
# is hazel/, which has no lv_conf.h).
set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/sim/lv_conf.h" CACHE PATH "hazel sim lv_conf.h")
add_subdirectory(${LVGL_DIR} lvgl)

# ---- SDL2 (LVGL's SDL window/mouse/keyboard driver) ----
set(SDL2_DIR "D:/env/SDL2-2.30.0/cmake" CACHE PATH "SDL2 cmake config dir")
find_package(SDL2 REQUIRED SDL2)
# SDL2main ships its own main()/WinMain redirection; tests provide their own
# main(), so drop it. Visible to tests/.
list(REMOVE_ITEM SDL2_LIBRARIES SDL2::SDL2main)
# LVGL's SDL driver sources need the SDL2 headers at compile time.
target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})

# hazel public headers include <lvgl.h>; expose lvgl through hazel_interface so
# every hazel_* library gets it.
target_link_libraries(hazel_interface INTERFACE lvgl)

# ---- hazel libraries (framework: hazel_library_named in each subdir) ----
add_subdirectory(src)    # hazel_core + hazel_ui (portable)
add_subdirectory(sim)    # hazel_sim (sim backend + hazel_sim_main launcher)

# ---- tests ----
add_subdirectory(tests)

# ---- WASM external-app PoC (needs deps/wasm3 + wabt; enable w/ -DHAZEL_BUILD_WASM=ON) ----
if(HAZEL_BUILD_WASM)
    add_subdirectory(wasm)
endif()
