# Plan: Hazel config system (Kconfig + hazel_conf.h) + wire framework to Zephyr

## Goals (from user)
1. Wire the hazel framework library to `hazel/zephyr` (reuse `hazel_core`/`hazel_ui` instead of re-listing sources). Approach: **`add_subdirectory(../src)` + link** into a Zephyr library.
2. Add a Kconfig + `hazel_conf.h` config system (LVGL-style): Kconfig for Zephyr, `hazel_conf.h` for non-Kconfig envs (PC sim), selected by a CMake option.
3. FindSDL2.cmake cleanup — **already cleared** (verified: not in `git status`).

## Design

### Config system (LVGL-style)

**`hazel/include/hazel/hazel_conf.h`** (new) — the config header. Mirrors `lv_conf.h`:
- When `HAZEL_CONF_SKIP` is defined (Kconfig mode), map `CONFIG_HAZEL_*` → `HAZEL_*` with defaults.
- Else (non-Kconfig), the `#else` block holds the editable values.

```c
#ifndef HAZEL_CONF_H
#define HAZEL_CONF_H
#ifdef HAZEL_CONF_SKIP
  /* Kconfig (Zephyr): CONFIG_HAZEL_* from autoconf.h */
  #ifndef CONFIG_HAZEL_NAV_MAX
    #define CONFIG_HAZEL_NAV_MAX 8
  #endif
  #define HAZEL_NAV_MAX CONFIG_HAZEL_NAV_MAX
#else
  /* Non-Kconfig (PC sim): edit these */
  #define HAZEL_NAV_MAX 8        /**< max app navigation stack depth */
#endif
#endif
```
(Only `HAZEL_NAV_MAX` for now — the one real tunable. Extensible.)

**`hazel/cmake/HazelConfig.cmake`** — add option + SKIP define:
```cmake
option(HAZEL_USE_KCONFIG "Use Kconfig for hazel config (e.g. Zephyr)" OFF)
if(HAZEL_USE_KCONFIG)
    hazel_compile_definitions(HAZEL_CONF_SKIP)   # on hazel_interface -> all hazel libs
endif()
```

**`hazel/src/app_manager.c`** — replace `#define HAZEL_NAV_MAX 8` with `#include <hazel/hazel_conf.h>` (resolves via `hazel_interface`'s PUBLIC `include/`).

**`hazel/zephyr/Kconfig`** — extend under `menuconfig HAZEL`:
```
if HAZEL
config HAZEL_NAV_MAX
    int "Max app navigation stack depth"
    default 8
endif
```
(Root `Kconfig` already `rsource`s `hazel/zephyr/Kconfig`.)

**Sim entry** (`hazel/CMakeLists.txt`): `HAZEL_USE_KCONFIG` defaults OFF → `hazel_conf.h` defaults used. No change needed beyond what HazelConfig adds. **Testable** — build + run `test_demo`.

### Wire framework to Zephyr (Q1: add_subdirectory + link)

**`hazel/zephyr/CMakeLists.txt`** — rewrite to reuse the framework libs instead of re-listing sources:
```cmake
include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/HazelConfig.cmake)
set(HAZEL_USE_KCONFIG ON CACHE BOOL "Use Kconfig for hazel config" FORCE)

if(CONFIG_HAZEL)
  # Portable hazel_core + hazel_ui via the framework (single source of truth).
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../src hazel_src)

  # lvgl is a Zephyr lib; expose it through hazel_interface so hazel_core/ui
  # (whose public headers include <lvgl.h>) compile + link.
  target_link_libraries(hazel_interface INTERFACE lvgl)

  zephyr_library_named(hazel)
  zephyr_library_sources(hazel_os_zephyr.c)
  target_include_directories(hazel
      PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/../include
      PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
  target_link_libraries(hazel PUBLIC hazel_core hazel_ui hazel_interface)
endif()
```
This removes the duplicated source list (`../src/app_manager.c`, `../src/ui/*.c`) — the framework owns it now.

### ⚠️ Untestable caveat
The **Zephyr/ESP32 build is not buildable here** (Defender/ninja block, per `docs/plan/hazel-library-pc-sim.md`). So the `hazel/zephyr` rewrite is **unverified**. Two specific risks:
- The Zephyr LVGL module's target name — assumed `lvgl`. If it's named differently, `target_link_libraries(hazel_interface INTERFACE lvgl)` needs adjusting.
- Plain `add_library(STATIC)` libs (`hazel_core`/`hazel_ui` from `hazel_library_named`) linked into a `zephyr_library_named` lib — should work with standard CMake linking, but Zephyr can be finicky.

I'll verify the **config system on the sim** (build + run `test_demo`). The Zephyr side you'll verify once the build is unblocked; I'll fix anything that comes up.

## Files
- **New:** `hazel/include/hazel/hazel_conf.h`
- **Edit:** `hazel/cmake/HazelConfig.cmake` (add `HAZEL_USE_KCONFIG` option + SKIP)
- **Edit:** `hazel/src/app_manager.c` (include hazel_conf.h, drop local `#define HAZEL_NAV_MAX`)
- **Edit:** `hazel/zephyr/Kconfig` (add `HAZEL_NAV_MAX`)
- **Edit:** `hazel/zephyr/CMakeLists.txt` (framework add_subdirectory + link) — untested
- No change to `hazel/CMakeLists.txt` (sim entry) beyond picking up the new option default.

## Verification
- Sim: `cmake -B build_hazel -S hazel -G Ninja -DCMAKE_C_COMPILER=... -DSDL2_DIR=... -DHAZEL_BUILD_SIM=ON && cmake --build build_hazel && ./hazel/sim/bin/test_demo.exe` → lifecycle logs reach `demo ->ACTIVE` (proves `hazel_conf.h` path works).
- Zephyr: deferred (build blocked).
