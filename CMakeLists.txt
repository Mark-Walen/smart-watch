#
# Copyright (c) 2026
# SPDX-License-Identifier: Apache-2.0
#
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(smart_watch)

target_sources(app PRIVATE src/main.c)

# LVGL music demo sources (not compiled by Zephyr's LVGL module)
if(CONFIG_LV_USE_DEMO_MUSIC)
  set(LVGL_DEMO_DIR ${ZEPHYR_LVGL_MODULE_DIR}/demos)
  target_include_directories(app PRIVATE ${LVGL_DEMO_DIR})
  target_sources(app PRIVATE
    ${LVGL_DEMO_DIR}/lv_demos.c
    ${LVGL_DEMO_DIR}/music/lv_demo_music.c
    ${LVGL_DEMO_DIR}/music/lv_demo_music_main.c
    ${LVGL_DEMO_DIR}/music/lv_demo_music_list.c
  )
  # Demo image assets (small variant for 240x284 display)
  if(CONFIG_LV_DEMO_MUSIC_LARGE)
    file(GLOB MUSIC_ASSETS ${LVGL_DEMO_DIR}/music/assets/*_large.c)
  else()
    file(GLOB MUSIC_ASSETS
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_cover_1.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_cover_2.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_cover_3.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_corner_left.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_corner_right.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_wave_top.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_wave_bottom.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_icon_1.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_icon_2.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_icon_3.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_icon_4.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_rnd.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_loop.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_prev.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_play.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_pause.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_next.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_slider_knob.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_logo.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_list_border.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_list_play.c
      ${LVGL_DEMO_DIR}/music/assets/img_lv_demo_music_btn_list_pause.c
    )
  endif()
  target_sources(app PRIVATE ${MUSIC_ASSETS})
endif()
