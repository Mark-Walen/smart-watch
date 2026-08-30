# SPDX-License-Identifier: Apache-2.0
#
# Hazel WASM external-app PoC (sim-only). Builds wasm3, the hazel_wasm loader
# (host imports + adapter), compiles app.wat -> app.wasm, and the test_wasm
# sim test. Gated on HAZEL_BUILD_WASM; needs deps/wasm3.
set(WASM3_DIR ${HAZEL_BASE}/../deps/wasm3)
if(NOT EXISTS ${WASM3_DIR}/source/wasm3.h)
    message(FATAL_ERROR
        "wasm3 not found at ${WASM3_DIR}/source/wasm3.h. "
        "Download it first, e.g.:\n"
        "  curl -L https://github.com/wasm3/wasm3/archive/refs/heads/main.tar.gz "
        "| tar -xz -C deps && mv deps/wasm3-main deps/wasm3")
endif()

# ---- wasm3 runtime ----
file(GLOB WASM3_SOURCES ${WASM3_DIR}/source/*.c)
add_library(wasm3 STATIC ${WASM3_SOURCES})
target_include_directories(wasm3 PUBLIC ${WASM3_DIR}/source)

# ---- hazel_wasm: loader + host imports + adapter ----
# Links wasm3 + hazel_interface (lvgl + include/). hazel_* symbols stay
# undefined here and are resolved by the test exe linking hazel_libs.
add_library(hazel_wasm STATIC hazel_wasm.c)
target_link_libraries(hazel_wasm PUBLIC wasm3 hazel_interface)

# ---- app.wat -> app.wasm ----
find_program(WAT2WASM NAMES wat2wasm REQUIRED)
set(APP_WASM ${CMAKE_CURRENT_BINARY_DIR}/app.wasm)
add_custom_command(
    OUTPUT  ${APP_WASM}
    COMMAND ${WAT2WASM} ${CMAKE_CURRENT_SOURCE_DIR}/app.wat -o ${APP_WASM}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/app.wat
    COMMENT "Compiling app.wat -> app.wasm"
    VERBATIM)
add_custom_target(hazel_wasm_app DEPENDS ${APP_WASM})

# ---- test_wasm ----
add_executable(test_wasm test_wasm.c)
target_compile_definitions(test_wasm PRIVATE
    LV_CONF_INCLUDE_SIMPLE
    HAZEL_WASM_APP_PATH="${APP_WASM}")
target_link_libraries(test_wasm PRIVATE
    hazel_wasm hazel_sim hazel_libs
    lvgl lvgl::examples lvgl::demos lvgl::thorvg
    ${SDL2_LIBRARIES}
    m pthread)
add_dependencies(test_wasm hazel_wasm_app)
add_custom_target(run_test_wasm COMMAND $<TARGET_FILE:test_wasm> DEPENDS test_wasm)
