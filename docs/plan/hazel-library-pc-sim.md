# Plan: Hazel as a portable library + LVGL PC simulator

**Status:** Proposed
**Date:** 2026-07-18
**Supersedes:** the ad-hoc `src/hazel/` from the v1.1 implementation start.

## Goal

Restructure hazel into a **portable C library** (LVGL-based) with two backends:

1. **Zephyr backend** (ESP32 deploy) - hazel as a Zephyr library with its own
   `Kconfig` + `CMakeLists.txt`. (User directive 1.)
2. **Sim backend** (PC testing) - a standalone **LVGL SDL simulator** built with
   MinGW + SDL2 on native Windows, so we can "test on PC first". (User directive 2.)

The core is LVGL-only + a tiny OS abstraction that each backend implements.
Fallible functions return `int` (`0` / `-errno` from `<errno.h>`).

## Decisions (locked)

- **Sim toolchain: MinGW + SDL2** (native Windows). MinGW is already installed;
  LVGL's SDL sim builds fine with gcc. SDL2 will be added. **No MSVC needed.**
- **WSL2 / native_sim is a fallback only** - WSL2 is installed but has no Linux
  distro yet; setting one up + Zephyr-in-WSL is more work than the standalone
  sim. Defer unless the SDL path blocks us.
- **LVGL source**: reuse the Zephyr module copy at
  `D:/env/zephyrproject/modules/lib/gui/lvgl` (it has `src/drivers/sdl/`).
- **errno convention**: Zephyr-style - `0` success, negative `-errno` failure.

## Why a portable core

Directive 1 (Zephyr library) and directive 2 (LVGL PC sim, which has no Zephyr)
conflict unless hazel's core never calls Zephyr directly. So the core goes
through a small `hazel_os` abstraction; Zephyr and sim each implement it. Bonus:
the UI logic becomes unit-testable and the sim runs without WSL.

## Structure

```
hazel/                              the library (moved out of src/hazel/)
  include/hazel/                    PUBLIC API (portable; LVGL only)
    hazel.h                         umbrella
    app.h                           hazel_app_t, delegate, hazel_app_state_t
    app_manager.h                   hazel_init/open/home/back/run
    ui.h                            view + components + binding decls
  src/                              implementation + INTERNAL headers only
    hazel_internal.h
    hazel_os.h                      OS abstraction (sleep/malloc/log) - internal
    app.c
    app_manager.c                   lifecycle + nav + cadence (uses hazel_os)
    ui/{view,components,binding}.c
  zephyr/                           Zephyr backend
    Kconfig                         CONFIG_HAZEL=y (+ log level)
    CMakeLists.txt                  zephyr_library_named(hazel)
    hazel_os_zephyr.c               k_msleep / k_malloc / LOG impl
  sim/                              PC sim backend (LVGL SDL, MinGW)
    CMakeLists.txt                  standalone: LVGL + SDL2 + hazel + sim
    hazel_os_sim.c                  Sleep / malloc / printf impl
    main.c                          SDL window, LVGL SDL driver, hazel bootstrap
    lv_conf.h                       LVGL config for the sim
src/
  main.c                            Zephyr app entry (display setup + hazel)
  apps/demo/demo_app.c              portable demo app (hazel API only)
```

Rule (directive 1): **public headers live in `include/`; only private/internal
headers live next to source in `src/`.**

## `hazel_os` (internal abstraction)

The core calls only these - never Zephyr directly:

- `hazel_os_sleep_ms(uint32_t ms)`
- `hazel_os_malloc(size_t) / hazel_os_free(void *)`
- `HAZEL_LOG_INF / WRN / ERR (...)`

Implementations:

- **Zephyr** (`zephyr/hazel_os_zephyr.c`): `k_msleep`, `k_malloc`, `LOG_*`.
- **Sim** (`sim/hazel_os_sim.c`): `Sleep`/`usleep`, `malloc`, `printf`.

Display setup leaves hazel and moves to each backend's `main.c` (Zephyr:
`display_blanking_off(dev)`; sim: LVGL SDL driver). So `hazel_init()` takes no
display argument.

## Public API -> errno

- `int hazel_init(void)` -> `0`.
- `int hazel_open(hazel_app_t *)` -> `0` / `-EINVAL` / `-ENOMEM`.
- `int hazel_home(void)`, `int hazel_back(void)` -> `0` / `-EAGAIN`.
- `void hazel_run(void)` -> loop (never returns).
- `hazel_view_t *hazel_view_create(lv_obj_t *)` -> `NULL` on fail.
- `lv_obj_t *hazel_{label,button,row}_create(...)` -> `NULL` on fail.
- `int hazel_bind_text(...)` -> `0` / `-EINVAL`.

Callers check `< 0` for errors.

## Zephyr backend

- `Kconfig`: `config HAZEL bool "Hazel UI framework" default y`
  (+ `HAZEL_LOG_LEVEL`). Sourced via the app's Kconfig.
- `CMakeLists.txt`: `zephyr_library_named(hazel)`; sources = `../src/*.c` +
  `hazel_os_zephyr.c`; public include `../include`, private `../src`.
- App `CMakeLists.txt`: `add_subdirectory(hazel/zephyr)`; app sources
  `src/main.c` + `src/apps/demo/demo_app.c`; link `hazel`.
- `src/main.c`: `DEVICE_DT_GET` display, `display_blanking_off`, `hazel_init()`,
  `hazel_open(&demo_app)`, `hazel_run()`.

## Sim backend (LVGL SDL, MinGW, PC)

- `sim/CMakeLists.txt`: `find_package(SDL2)`; `add_subdirectory(
  D:/env/zephyrproject/modules/lib/gui/lvgl lvgl)`; compile hazel `src/*.c` +
  `sim/hazel_os_sim.c` + `sim/main.c` + `demo_app.c`; link LVGL + SDL2;
  provide `lv_conf.h`.
- `sim/main.c`: SDL init, LVGL SDL window + mouse driver (`lv_sdl_window`,
  `lv_sdl_mouse`), `hazel_init()` -> `hazel_open(&demo_app)` -> `hazel_run()`
  (loops `lv_task_handler` + `hazel_os_sleep_ms`; SDL events pumped by LVGL's
  SDL driver).
- Result: a PC window showing the demo, mouse = touch. Fast edit-compile-run.

## Demo app

`demo_app.c` is portable (hazel API + LVGL only) - identical source in both
backends.

## Phasing

- **Step A - portable core + Zephyr backend:** move hazel to the new layout; add
  `hazel_os` + Zephyr impl; `Kconfig`; `CMakeLists.txt`; errno signatures;
  update Zephyr `main.c` + app `CMakeLists`. (Build-verifies once the
  Defender/ninja block is fixed.)
- **Step B - sim backend:** `sim/CMakeLists.txt` + `os_sim.c` + `main.c` +
  `lv_conf.h`. Build on PC with MinGW + SDL2, run the demo in a window.
  (Verifies on PC now - does **not** need the ESP32 ninja fix, so this is the
  path to actually see hazel run while the Defender issue is unresolved and
  SDL2 is installed.)

## Requirements / assumptions

- Sim needs **SDL2 dev + MinGW** (MinGW present; SDL2 to be installed). Install
  SDL2 via MSYS2 (`pacman -S mingw-w64-x86_64-SDL2`) or vcpkg.
- LVGL source: reuse `D:/env/zephyrproject/modules/lib/gui/lvgl`.
- WSL2 fallback available if SDL2 blocks us (needs a Linux distro + Zephyr in
  WSL - more setup).

## Verification

- **Step A**: `west build -b esp32s3_devkitc/esp32s3/procpu` (after ninja fix) +
  flash shows the demo; `hazel_home()`/reopen demonstrates BACKGROUND->foreground.
- **Step B**: `cmake -B build -S hazel/sim && cmake --build build` then run the
  exe - a window shows the demo; mouse click on buttons fires handlers. This is
  the primary dev loop going forward.

## Out of scope (deferred)

- Full component library (label/button/row only for now); in-app nav modes
  (push/pop/modal/swipe); input routing + gestures; power/sleep; `SUSPENDED`/
  memory policy; services; the Music app; the `.hsx` frontend (Python DSL only).
- Step 2 of the v1.1 plan (the Python DSL generator) is paused while we
  restructure; it targets the same runtime API and resumes after.
