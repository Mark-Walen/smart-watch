#
# Copyright (c) 2026
# SPDX-License-Identifier: Apache-2.0
#
cmake_minimum_required(VERSION 3.20.0)

# Allow this application to carry its custom SF32LB52J board definition.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(smart_watch)

# Hazel UI framework (Zephyr backend). Creates the `hazel` library target,
# auto-linked into the app; exposes <hazel/hazel.h>.
add_subdirectory(hazel/zephyr)

target_sources(app PRIVATE
  src/main.c
)

target_include_directories(app PRIVATE include)

if(CONFIG_BOARD_SF32LB52_DEVKIT_NANO)
  target_sources(app PRIVATE
    src/modules/aec.c
    src/modules/audio_session.c
    src/modules/buttons.c
    src/modules/bond_store.c
    src/modules/haptics.c
    src/modules/imu.c
    src/modules/light.c
    src/modules/magnetometer.c
    src/modules/network.c
    src/modules/recorder.c
    src/modules/speaker.c
    src/modules/storage.c
  )
endif()

if(CONFIG_BOARD_SF32LB52_DEVKIT_NANO AND CONFIG_DISPLAY)
  target_sources(app PRIVATE src/drivers/display_am213q410502lk.c)
endif()

if(CONFIG_HAZEL)
  target_sources(app PRIVATE src/apps/demo/demo_app.c)
endif()
