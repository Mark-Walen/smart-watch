hazel_library_named(hazel_core)
hazel_library_sources(hazel_core
    app_manager.c
)
add_subdirectory(ui)

hazel_include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_link_libraries(hazel_core PUBLIC hazel_interface)

# hazel_libs: umbrella over the portable hazel OBJECT libraries so consumers
# (sim tests, zephyr backend) link one target instead of listing them. OBJECT
# objects don't propagate through a plain INTERFACE link, so forward them via
# $<TARGET_OBJECTS:> in INTERFACE_SOURCES (the CMake idiom). hazel_interface
# carries the include/ path + lvgl usage requirements.
add_library(hazel_libs INTERFACE)
target_sources(hazel_libs INTERFACE
    $<TARGET_OBJECTS:hazel_core>
    $<TARGET_OBJECTS:hazel_ui>)
target_link_libraries(hazel_libs INTERFACE hazel_interface)

# Distributable static archive of the portable hazel (core + UI). Built only
# when HAZEL_BUILD_LIB=ON; the sim/tests use the OBJECT libs above directly.
# hazel_os_* are intentionally left undefined - the consumer links libhazel.a
# + their own hazel_os backend + LVGL (and resolves the hazel_core <-> backend
# link dependency, e.g. with --start-group or correct ordering). Build a
# release with -DCMAKE_BUILD_TYPE=Release.
if(HAZEL_BUILD_LIB)
    add_library(hazel STATIC
        $<TARGET_OBJECTS:hazel_core>
        $<TARGET_OBJECTS:hazel_ui>)
    target_link_libraries(hazel PUBLIC hazel_interface)
    set_target_properties(hazel PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
        OUTPUT_NAME hazel)
endif()

