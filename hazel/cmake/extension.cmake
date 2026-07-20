function(hazel_sources)
  foreach(arg ${ARGV})
    if(IS_DIRECTORY ${arg})
      message(FATAL_ERROR "hazel_sources() was called on a directory")
    endif()
    target_sources(hazel PRIVATE ${arg})
  endforeach()
endfunction()

# https://cmake.org/cmake/help/latest/command/target_include_directories.html
function(hazel_include_directories)
  target_include_directories(hazel_interface INTERFACE ${ARGV})
endfunction()

# https://cmake.org/cmake/help/latest/command/target_include_directories.html
function(hazel_system_include_directories)
  target_include_directories(hazel_interface SYSTEM INTERFACE ${ARGV})
endfunction()

# https://cmake.org/cmake/help/latest/command/target_compile_definitions.html
function(hazel_compile_definitions)
  target_compile_definitions(hazel_interface INTERFACE ${ARGV})
endfunction()

# https://cmake.org/cmake/help/latest/command/target_compile_options.html
function(hazel_compile_options)
  if(ARGV0 STREQUAL "PROPERTY")
    set(property $<TARGET_PROPERTY:compiler,${ARGV1}>)
    set(property_defined $<BOOL:${property}>)
    if(ARGC GREATER 3)
      message(FATAL_ERROR "hazel_compile_options(PROPERTY <prop> [<var>]) "
                          "called with too many arguments."
      )
    elseif(ARGC EQUAL 3)
      target_compile_options(hazel_interface INTERFACE $<${property_defined}:${property}${ARGV2}>)
    else()
      target_compile_options(hazel_interface INTERFACE ${property})
    endif()
  else()
    target_compile_options(hazel_interface INTERFACE ${ARGV})
  endif()
endfunction()

# https://cmake.org/cmake/help/latest/command/target_link_libraries.html
function(hazel_link_libraries)
  if(ARGV0 STREQUAL "PROPERTY")
    set(property $<TARGET_PROPERTY:linker,${ARGV1}>)
    set(property_defined $<BOOL:${property}>)
    if(ARGC GREATER 3)
      message(FATAL_ERROR "hazel_link_options(PROPERTY <prop> [<val>]) "
                          "called with too many arguments."
      )
    elseif(ARGC EQUAL 3)
      target_link_libraries(hazel_interface INTERFACE $<${property_defined}:${property}${ARGV2}>)
    else()
      target_link_libraries(hazel_interface INTERFACE ${property})
    endif()
  else()
    target_link_libraries(hazel_interface INTERFACE ${ARGV})
  endif()
endfunction()

function(hazel_libc_link_libraries)
  set_property(TARGET hazel_interface APPEND PROPERTY LIBC_LINK_LIBRARIES ${ARGV})
endfunction()

# See this file section 3.1. target_cc_option
function(hazel_cc_option)
  foreach(arg ${ARGV})
    target_cc_option(hazel_interface INTERFACE ${arg})
  endforeach()
endfunction()

function(hazel_cc_option_fallback option1 option2)
    target_cc_option_fallback(hazel_interface INTERFACE ${option1} ${option2})
endfunction()

function(hazel_ld_options)
    target_ld_options(hazel_interface INTERFACE ${ARGV})
endfunction()

macro(hazel_library)
  hazel_check_no_arguments(hazel_library ${ARGN})

  hazel_library_get_current_dir_lib_name(${HAZEL_BASE} lib_name)
  hazel_library_named(${lib_name})
endmacro()

# Determines what the current directory's lib name would be according to the
# provided base and writes it to the argument "lib_name"
macro(hazel_library_get_current_dir_lib_name base lib_name)
  # Remove the prefix (/home/sebo/zephyr/driver/serial/CMakeLists.txt => driver/serial/CMakeLists.txt)
  file(RELATIVE_PATH name ${base} ${CMAKE_CURRENT_LIST_FILE})

  # Remove the filename (driver/serial/CMakeLists.txt => driver/serial)
  get_filename_component(name ${name} DIRECTORY)

  # Replace / with __ (driver/serial => driver__serial)
  string(REGEX REPLACE "/" "__" name ${name})

  # Replace : with __ (C:/zephyrproject => C____zephyrproject)
  string(REGEX REPLACE ":" "__" name ${name})

  # Replace ~ with - (driver~serial => driver-serial)
  string(REGEX REPLACE "~" "-" name ${name})

  set(${lib_name} ${name})
endmacro()

# Constructor with an explicitly given name. Creates an OBJECT library,
# registers it in HAZEL_LIBS, and sets HAZEL_CURRENT_LIBRARY. Does NOT auto-link
# hazel_interface - callers link it explicitly so each lib controls its own
# usage-requirement propagation.
#
# OBJECT (not STATIC) on purpose: the portable hazel_core calls hazel_os_*
# which the backend defines, and the backend's launcher calls hazel_* - a link
# cycle if these are separate static archives (the linker can't resolve without
# --start-group, which Zephyr doesn't use). OBJECT libs merge their objects
# into whatever links them, so there's no archive ordering problem.
macro(hazel_library_named name)
  hazel_check_no_arguments(hazel_library_named ${ARGN})

  # This is a macro because we need add_library() to be executed
  # within the scope of the caller.
  set(HAZEL_CURRENT_LIBRARY ${name})
  add_library(${name} OBJECT)

  hazel_append_cmake_library(${name})
endmacro()

# Provides amend functionality to a Hazel library for out-of-tree usage.
#
# Usage:
#   hazel_library_amend([<dir>])
#
# When called from a Hazel module, the corresponding zephyr library defined
# within Hazel will be looked up.
#
# <dir>: Use '<dir>' as out-of-tree base directory from where the Hazel
#        library name shall be generated.
#        <dir> can be used in cases where the structure for the library is not
#        placed directly at the HAZEL_MODULE's root directory or for cases
#        where the module integration file is located in a 'MODULE_EXT_ROOT'.
#
# Note, in order to ensure correct library when amending, the folder structure
# in the Hazel module or '<dir>' base directory must resemble the structure
# used in Hazel, as example:
#
# Example: to amend the zephyr library created in
# HAZEL_BASE/drivers/entropy/CMakeLists.txt
# add the following file:
# HAZEL_MODULE/drivers/entropy/CMakeLists.txt
# with content:
# hazel_library_amend()
# hazel_library_sources(...)
#
# It is also possible to use generator expression when amending to Hazel
# libraries.
#
# For example, in case it is required to expose the Hazel library's folder as
# include path then the following is possible:
# hazel_library_amend()
# hazel_library_include_directories($<TARGET_PROPERTY:SOURCE_DIR>)
#
# See the CMake documentation for more target properties or generator
# expressions.
#
macro(hazel_library_amend)
  # This is a macro because we need to ensure the HAZEL_CURRENT_LIBRARY and
  # following hazel_library_* calls are executed within the scope of the
  # caller.
  if(NOT HAZEL_CURRENT_MODULE_DIR)
    message(FATAL_ERROR "Function only available for Hazel modules.")
  endif()

  if(${ARGC} EQUAL 1)
    hazel_library_get_current_dir_lib_name(${ARGV0} lib_name)
  else()
    hazel_library_get_current_dir_lib_name(${HAZEL_CURRENT_MODULE_DIR} lib_name)
  endif()

  set(HAZEL_CURRENT_LIBRARY ${lib_name})
endmacro()

function(hazel_link_interface interface)
  target_link_libraries(${interface} INTERFACE hazel_interface)
endfunction()

#
# hazel_library versions of normal CMake target_<func> functions
# Note, paths passed to this function must be relative in order
# to support the library relocation feature of hazel_code_relocate
#
function(hazel_library_sources name source)
  target_sources(${name} PRIVATE ${source} ${ARGN})
endfunction()

function(hazel_library_include_directories)
  target_include_directories(${HAZEL_CURRENT_LIBRARY} PRIVATE ${ARGN})
endfunction()

function(hazel_library_link_libraries item)
  target_link_libraries(${HAZEL_CURRENT_LIBRARY} PUBLIC ${item} ${ARGN})
endfunction()

function(hazel_library_compile_definitions item)
  target_compile_definitions(${HAZEL_CURRENT_LIBRARY} PRIVATE ${item} ${ARGN})
endfunction()

function(hazel_library_compile_options item)
  # The compiler is relied upon for sane behaviour when flags are in
  # conflict. Compilers generally give precedence to flags given late
  # on the command line. So to ensure that hazel_library_* flags are
  # placed late on the command line we create a dummy interface
  # library and link with it to obtain the flags.
  #
  # Linking with a dummy interface library will place flags later on
  # the command line than the flags from hazel_interface because
  # hazel_interface will be the first interface library that flags
  # are taken from.

  string(MD5 uniqueness "${ARGV}")
  set(lib_name options_interface_lib_${uniqueness})

  if(NOT TARGET ${lib_name})
    # Create the unique target only if it doesn't exist.
    add_library(           ${lib_name} INTERFACE)
    target_compile_options(${lib_name} INTERFACE ${item} ${ARGN})
  endif()

  target_link_libraries(${HAZEL_CURRENT_LIBRARY} PRIVATE ${lib_name})
endfunction()

function(hazel_library_cc_option)
  foreach(option ${ARGV})
    string(MAKE_C_IDENTIFIER check${option} check)
    hazel_check_compiler_flag(C ${option} ${check})

    if(${${check}})
      hazel_library_compile_options(${option})
    endif()
  endforeach()
endfunction()

function(hazel_library_add_dependencies)
  add_dependencies(${HAZEL_CURRENT_LIBRARY} ${ARGN})
endfunction()

# Add the existing CMake library 'library' to the global list of
# Hazel CMake libraries. This is done automatically by the
# constructor but must be called explicitly on CMake libraries that do
# not use a zephyr library constructor.
function(hazel_append_cmake_library library)
  if(TARGET hazel_pre0)
    message(WARNING
      "hazel_library() or hazel_library_named() called in Hazel CMake "
      "application mode. `${library}` will not be treated as a Hazel library."
      "To create a Hazel library in Hazel CMake kernel mode consider "
      "creating a Hazel module. See more here: "
      "https://docs.zephyrproject.org/latest/guides/modules.html"
    )
  endif()
  set_property(GLOBAL APPEND PROPERTY HAZEL_LIBS ${library})
endfunction()

# Add the imported library 'library_name', located at 'library_path' to the
# global list of Hazel CMake libraries.
function(hazel_library_import library_name library_path)
  add_library(${library_name} STATIC IMPORTED GLOBAL)
  set_target_properties(${library_name}
    PROPERTIES IMPORTED_LOCATION
    ${library_path}
    )
  hazel_append_cmake_library(${library_name})
endfunction()

# Place the current zephyr library in the application memory partition.
#
# The partition argument is the name of the partition where the library shall
# be placed.
#
# Note: Ensure the given partition has been defined using
#       K_APPMEM_PARTITION_DEFINE in source code.
function(hazel_library_app_memory partition)
  set_property(TARGET hazel_property_target
               APPEND PROPERTY COMPILE_OPTIONS
               "-l" $<TARGET_FILE_NAME:${HAZEL_CURRENT_LIBRARY}> "${partition}")
endfunction()

# Configure a Hazel library specific property.
#
# Usage:
#   hazel_library_property(<property> <value>)
#
# Current Hazel library specific properties that are supported:
# ALLOW_EMPTY <TRUE:FALSE>: Allow a Hazel library to be empty.
#                           An empty Hazel library will generate a CMake
#                           configure time warning unless `ALLOW_EMPTY` is TRUE.
function(hazel_library_property)
  set(single_args "ALLOW_EMPTY")
  cmake_parse_arguments(LIB_PROP "" "${single_args}" "" ${ARGN})

  if(LIB_PROP_UNPARSED_ARGUMENTS)
      message(FATAL_ERROR "hazel_library_property(${ARGV0} ...) given unknown arguments: ${FILE_UNPARSED_ARGUMENTS}")
  endif()

  foreach(arg ${single_args})
    if(DEFINED LIB_PROP_${arg})
      set_property(TARGET ${HAZEL_CURRENT_LIBRARY} PROPERTY ${arg} ${LIB_PROP_${arg}})
    endif()
  endforeach()
endfunction()

# 1.2.1 hazel_interface_library_*
#
# A Hazel interface library is a thin wrapper over a CMake INTERFACE
# library. The most important responsibility of this abstraction is to
# ensure that when a user KConfig-enables a library then the header
# files of this library will be accessible to the 'app' library.
#
# This is done because when a user uses Kconfig to enable a library he
# expects to be able to include its header files and call its
# functions out-of-the box.
#
# A Hazel interface library should be used when there exists some
# build information (include directories, defines, compiler flags,
# etc.) that should be applied to a set of Hazel libraries and 'app'
# might be one of these libraries.
#
# Hazel libraries must explicitly call
# hazel_library_link_libraries(<interface_library>) to use this build
# information. 'app' is treated as a special case for usability
# reasons; a Kconfig option (CONFIG_APP_LINK_WITH_<interface_library>)
# should exist for each interface_library and will determine if 'app'
# links with the interface_library.
#
# This API has a constructor like the hazel_library API has, but it
# does not have wrappers over the other cmake target functions.
macro(hazel_interface_library_named name)
  add_library(${name} INTERFACE)
  set_property(GLOBAL APPEND PROPERTY HAZEL_INTERFACE_LIBS ${name})
endmacro()
