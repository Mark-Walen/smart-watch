# SPDX-License-Identifier: Apache-2.0
#
# HazelConfig.cmake - package setup.
#
# Include this before add_subdirectory(hazel/src) to bring in the version,
# build-time helper macros, and build options:
#
#   include(hazel/cmake/HazelConfig.cmake)
#   add_subdirectory(hazel/src)
#
# Dependency: LVGL (the `lvgl` target) must be made available by the consumer
# before hazel_core/hazel_ui are linked (they use <lvgl.h> in their public
# headers). The sim and zephyr backends each set up LVGL their own way.
#
# For an installed/exported hazel, find_package(Hazel) loads this file too; the
# exported targets (hazel::hazel_core, hazel::hazel_ui) come from hazel-targets.cmake
# produced by install(EXPORT hazelTargets).

set(HAZEL_RELATIVE_DIR "../")
set(HAZEL_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/../")

# Hazel_BASE / HAZEL_BASE = absolute path to the hazel source tree, analogous
# to Zephyr's ZEPHYR_BASE. Hazel_BASE is the public variable; HAZEL_BASE is
# what the hazel_* macros in extension.cmake consume (e.g. hazel_library).
get_filename_component(Hazel_BASE "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(Hazel_BASE "${Hazel_BASE}" CACHE PATH "Path to the hazel source tree")
set(HAZEL_BASE  "${Hazel_BASE}")

include("${CMAKE_CURRENT_LIST_DIR}/HazelVersion.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/extension.cmake")

#
# Helper macro for verifying that no unexpected arguments are provided.
#
# A FATAL_ERROR will be raised if any unexpected argument is given.
#
# Usage:
#   hazel_check_no_arguments(<function_name> ${ARGN})
#
macro(hazel_check_no_arguments function)
  if(${ARGC} GREATER 1)
    message(FATAL_ERROR "${function} called with unexpected argument(s): ${ARGN}")
  endif()
endmacro()

# The umbrella INTERFACE library for hazel's public usage requirements
# (include dirs / compile options / definitions). Created here so the
# hazel_include_directories() and hazel_library_* helpers can reference it
# before hazel/src is added. Skipped for installed use (find_package(Hazel))
# where targets come from hazel-targets.cmake.
if(NOT TARGET hazel_interface)
  add_library(hazel_interface INTERFACE)
endif()

# ---- Build options ----
option(HAZEL_BUILD_SIM   "Build the hazel PC simulator (SDL2 + LVGL)" OFF)
option(HAZEL_BUILD_TESTS "Build hazel unit tests" OFF)
option(HAZEL_BUILD_LIB   "Build distributable hazel static library (libhazel.a)" OFF)
option(HAZEL_BUILD_WASM  "Build hazel WASM external-app PoC (needs deps/wasm3 + wabt)" OFF)
option(Hazel_USE_LVGL "Enable LVGL support" ON)

# When ON (e.g. Zephyr), config comes from Kconfig (CONFIG_HAZEL_* in
# autoconf.h); define HAZEL_CONF_SKIP so <hazel/hazel_conf.h> ignores its
# non-Kconfig defaults. When OFF (PC sim), hazel_conf.h's values are used.
option(HAZEL_USE_KCONFIG "Use Kconfig for hazel config (e.g. Zephyr)" OFF)
if(HAZEL_USE_KCONFIG)
    hazel_compile_definitions(HAZEL_CONF_SKIP)
endif()

# ---- Installed-package target import (no-op in-tree) ----
# When loaded via find_package(Hazel), pull in the exported targets if present.
if(NOT TARGET hazel::hazel_core)
    include("${CMAKE_CURRENT_LIST_DIR}/hazel-targets.cmake" OPTIONAL RESULT_VARIABLE _hazel_targets)
endif()

message(STATUS "Hazel ${HAZEL_VERSION} (SIM=${HAZEL_BUILD_SIM}, TESTS=${HAZEL_BUILD_TESTS})")
