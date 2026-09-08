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

# Reuse the Opus 1.4 sources shipped with the SiFli SDK.  The SDK's talkback
# example uses this same fixed-point configuration on SF32 devices.
set(SIFLI_OPUS_ROOT "$ENV{SIFLI_SDK_ROOT}/external/opus-1.4")
if(NOT EXISTS "${SIFLI_OPUS_ROOT}/include/opus.h")
  set(SIFLI_OPUS_ROOT "D:/env/SiFli-SDK/external/opus-1.4")
endif()
if(NOT EXISTS "${SIFLI_OPUS_ROOT}/include/opus.h")
  message(FATAL_ERROR "SiFli Opus sources not found; set SIFLI_SDK_ROOT")
endif()

file(GLOB OPUS_CELT_SOURCES "${SIFLI_OPUS_ROOT}/celt/*.c")
file(GLOB OPUS_SILK_SOURCES "${SIFLI_OPUS_ROOT}/silk/*.c")
file(GLOB OPUS_SILK_FIXED_SOURCES "${SIFLI_OPUS_ROOT}/silk/fixed/*.c")
file(GLOB OPUS_API_SOURCES "${SIFLI_OPUS_ROOT}/src/*.c")
list(FILTER OPUS_CELT_SOURCES EXCLUDE REGEX ".*(demo|test)\\.c$")
list(FILTER OPUS_API_SOURCES EXCLUDE REGEX ".*(demo|test|compare)\\.c$")

add_library(sifli_opus STATIC
  ${OPUS_CELT_SOURCES}
  ${OPUS_SILK_SOURCES}
  ${OPUS_SILK_FIXED_SOURCES}
  ${OPUS_API_SOURCES}
)
target_link_libraries(sifli_opus PRIVATE zephyr_interface)
target_include_directories(sifli_opus PUBLIC
  "${CMAKE_CURRENT_LIST_DIR}/opus_compat"
  "${SIFLI_OPUS_ROOT}"
  "${SIFLI_OPUS_ROOT}/include"
  "${SIFLI_OPUS_ROOT}/src"
  "${SIFLI_OPUS_ROOT}/silk"
  "${SIFLI_OPUS_ROOT}/silk/fixed"
  "${SIFLI_OPUS_ROOT}/celt"
)
target_compile_definitions(sifli_opus PRIVATE
  BF0_ACPU
  OPUS_BUILD
  OPUS_CELT_SUPPORT
  FIXED_POINT
  DISABLE_FLOAT_API
  HAVE_ALLOCA_H
  HAVE_LRINTF
  USE_ALLOCA
)
target_compile_options(sifli_opus PRIVATE -Wno-unused-function -Wno-unused-parameter)

target_include_directories(app PRIVATE ../../include)
target_sources(app PRIVATE
  src/main.c
  ../../src/modules/network.c
  ../../src/modules/bond_store.c
)
target_link_libraries(app PRIVATE sifli_opus)

# SiFli's low-power voice path uses the fixed-point WebRTC AECM.  Build the
# same generic-C implementation here; unused WebRTC routines are discarded by
# the final section-GC link.
set(SIFLI_WEBRTC_ROOT "$ENV{SIFLI_SDK_ROOT}/external/WebRTC_audio_processing")
if(NOT EXISTS "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/aecm/include/echo_control_mobile.h")
  set(SIFLI_WEBRTC_ROOT "D:/env/SiFli-SDK/external/WebRTC_audio_processing")
endif()
if(NOT EXISTS "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/aecm/include/echo_control_mobile.h")
  message(FATAL_ERROR "SiFli WebRTC AECM sources not found; set SIFLI_SDK_ROOT")
endif()

file(GLOB WEBRTC_COMMON_SOURCES "${SIFLI_WEBRTC_ROOT}/webrtc/common_audio/*.c")
file(GLOB WEBRTC_SPL_SOURCES "${SIFLI_WEBRTC_ROOT}/webrtc/common_audio/signal_processing/*.c")
file(GLOB WEBRTC_AECM_SOURCES "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/aecm/*.c")
file(GLOB WEBRTC_UTILITY_SOURCES "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/utility/*.c")
add_library(sifli_webrtc_aecm STATIC
  ${WEBRTC_COMMON_SOURCES}
  ${WEBRTC_SPL_SOURCES}
  ${WEBRTC_AECM_SOURCES}
  ${WEBRTC_UTILITY_SOURCES}
)
target_link_libraries(sifli_webrtc_aecm PRIVATE zephyr_interface)
target_include_directories(sifli_webrtc_aecm PUBLIC
  "${CMAKE_CURRENT_LIST_DIR}/webrtc_compat"
  "${SIFLI_WEBRTC_ROOT}"
  "${SIFLI_WEBRTC_ROOT}/webrtc/common_audio"
  "${SIFLI_WEBRTC_ROOT}/webrtc/common_audio/signal_processing"
  "${SIFLI_WEBRTC_ROOT}/webrtc/common_audio/signal_processing/include"
  "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/aecm"
  "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/aecm/include"
  "${SIFLI_WEBRTC_ROOT}/webrtc/modules/audio_processing/utility"
  "${SIFLI_WEBRTC_ROOT}/webrtc/system_wrappers/include"
)
target_compile_definitions(sifli_webrtc_aecm PRIVATE FFT_USING_WEBRTC)
target_compile_options(sifli_webrtc_aecm PRIVATE
  -Wno-unused-function
  -Wno-unused-parameter
  -Wno-sign-compare
)
target_link_libraries(app PRIVATE sifli_webrtc_aecm)
