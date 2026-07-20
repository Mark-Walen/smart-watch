#
# Copyright (c) 2026
# SPDX-License-Identifier: Apache-2.0
#
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(smart_watch)

# Hazel UI framework (Zephyr backend). Creates the `hazel` library target,
# auto-linked into the app; exposes <hazel/hazel.h>.
add_subdirectory(hazel/zephyr)

target_sources(app PRIVATE
  src/main.c
  src/apps/demo/demo_app.c
)
