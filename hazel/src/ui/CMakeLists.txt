hazel_library_named(hazel_ui)
hazel_library_sources(hazel_ui
    binding.c
    components.c
    view.c
)
# <hazel/ui.h> + <lvgl.h> (via hazel_interface -> lvgl); src/ for "hazel_os.h".
hazel_library_link_libraries(hazel_interface)
hazel_library_include_directories(${CMAKE_CURRENT_SOURCE_DIR}/..)
