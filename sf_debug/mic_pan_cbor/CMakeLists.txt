# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

list(APPEND BOARD_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)

set(MIC_PAN_LOCAL_CONF ${CMAKE_CURRENT_LIST_DIR}/../../.tmp/mic_pan_cloud.conf)
if(EXISTS ${MIC_PAN_LOCAL_CONF})
  list(APPEND EXTRA_CONF_FILE ${MIC_PAN_LOCAL_CONF})
  message(STATUS "Using local microphone PAN cloud configuration")
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sf32_mic_pan_cbor)

target_include_directories(app PRIVATE ../../include)
target_sources(app PRIVATE
  src/main.c
  ../../src/modules/network.c
  ../../src/modules/bond_store.c
)
