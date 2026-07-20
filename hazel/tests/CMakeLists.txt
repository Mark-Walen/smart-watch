# SPDX-License-Identifier: Apache-2.0
#
# Hazel sim tests. Each test is an executable that links the hazel libraries
# (hazel_sim backend -> hazel_ui -> hazel_core, all via the framework) and
# drives a scenario in the LVGL SDL window. Mouse acts as touch.
#
# Add a test:
#   hazel_sim_test(<name> <sources...>)
# Build & run one:
#   cmake --build build_hazel --target run_<name>
#
# SDL2_LIBRARIES (already minus SDL2main) and the hazel_*/lvgl targets are
# inherited from hazel/CMakeLists.txt.

function(hazel_sim_test name)
    add_executable(${name} ${ARGN})
    target_compile_definitions(${name} PRIVATE LV_CONF_INCLUDE_SIMPLE)
    # hazel libs are OBJECT libraries, so their objects merge directly into the
    # test exe - no archive link-order/cycle issue, no --start-group needed.
    # hazel_libs pulls in hazel_core + hazel_ui + hazel_interface (-> lvgl).
    # lvgl (contains the SDL driver) must still come before SDL2 on the link line.
    target_link_libraries(${name} PRIVATE
        hazel_sim hazel_libs
        lvgl lvgl::examples lvgl::demos lvgl::thorvg
        ${SDL2_LIBRARIES}
        m pthread)
    add_custom_target(run_${name} COMMAND $<TARGET_FILE:${name}> DEPENDS ${name})
endfunction()

# Visual smoke test: launch the portable demo_app (same source the Zephyr
# backend uses) in the sim window. If the window opens and the lifecycle logs
# reach 'demo' ->ACTIVE, then hazel init + nav + lifecycle + components + the
# LVGL SDL driver all work end to end.
hazel_sim_test(test_demo
    test_demo.c
    ${HAZEL_BASE}/../src/apps/demo/demo_app.c)

# --- DSL generator test -------------------------------------------------------
# Builds src/apps/demo/demo.page.py -> generated/demo.c via
# scripts/hazel_ui_gen.py at build time, then runs the page in the sim.
# Verifies the Python DSL -> C -> hazel runtime path end to end.
find_program(HAZEL_PYTHON NAMES python python3 py REQUIRED)

set(HAZEL_DSL_SRC     ${HAZEL_BASE}/../src/apps)
set(HAZEL_DSL_SCRIPTS ${HAZEL_BASE}/../scripts)
set(HAZEL_DSL_GEN     ${CMAKE_CURRENT_BINARY_DIR}/generated)

add_custom_command(
    OUTPUT  ${HAZEL_DSL_GEN}/demo.c ${HAZEL_DSL_GEN}/demo.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${HAZEL_DSL_GEN}
    COMMAND ${HAZEL_PYTHON} ${HAZEL_DSL_SCRIPTS}/hazel_ui_gen.py
            --src ${HAZEL_DSL_SRC} --out ${HAZEL_DSL_GEN}
            --scripts ${HAZEL_DSL_SCRIPTS}
    DEPENDS ${HAZEL_DSL_SRC}/demo/demo.page.py
            ${HAZEL_DSL_SCRIPTS}/hazel_ui_gen.py
            ${HAZEL_DSL_SCRIPTS}/hazel/dsl.py
    COMMENT "Generating hazel DSL pages -> C"
    VERBATIM
)

hazel_sim_test(test_dsl
    test_dsl.c
    ${HAZEL_DSL_GEN}/demo.c
)
target_include_directories(test_dsl PRIVATE ${HAZEL_DSL_GEN})
