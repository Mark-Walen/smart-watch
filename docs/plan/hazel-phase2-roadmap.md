# Hazel Framework - Phase 2 Roadmap

**Status:** Proposed
**Date:** 2026-07-20
**Builds on:** Phase 1 (portable library + PC sim + Zephyr backend + DSL generator);
`docs/hazel-watch/app-lifecycle.md`, `docs/hazel-watch/ui-framework-v1.1.md`.

## Goal

Complete hazel toward the watchOS-inspired vision in `app-lifecycle.md`: the full
5-state lifecycle, system services, per-app navigation, power/AOD, and - the
capstone - **OTA-installable / uninstallable external apps** alongside internal
apps, with a stable **app ABI** as the contract between apps and the runtime.

## Guiding principles

1. **Sim-first.** Every item is built + tested on the PC sim (`hazel/sim`),
   then ported to Zephyr/ESP32. The sim is the dev loop; hardware-only paths
   get a sim stub.
2. **Portable core + backend.** New subsystems go through a `hazel_os`-style
   abstraction: portable interface in `include/hazel/`, per-backend impl in
   `sim/` and `zephyr/`. No hardware calls in the core.
3. **Stable app ABI.** `hazel_app_t` + the delegate vtable + the `hazel_*` C
   API is the contract **all** apps program against - internal (compiled in)
   and external (installed). Changes are versioned.
4. **Incremental.** Each phase is independently shippable and leaves the sim
   green. Later phases depend on earlier ones but don't block shipping them.

## Scope (7 work items)

1. SUSPENDED state + memory-pressure / timeout purge.
2. (B) INACTIVE entry (overlay / dim / inactivity timeout).
3. System services (`hazel_time`, `hazel_storage`, `hazel_power`, `hazel_audio`,
   `hazel_display`, `hazel_input`).
4. Per-app navigation (push/pop, modal, page-swipe, page appearance callbacks).
5. Input routing/gating (events only to the ACTIVE frontmost) + HOME interception.
6. AOD snapshot + power / light-sleep.
7. OTA external apps (internal vs external; dynamic install/uninstall) + app ABI.

## Phase ordering (dependency-driven)

| Phase | Items | Rationale |
|---|---|---|
| **2a** | (5) input gating + HOME, (4) per-app navigation | AppManager core completion. Everything UI depends on input + nav. |
| **2b** | (2) INACTIVE/dim timeout, (1) SUSPENDED/purge | Completes the 5-state lifecycle. Needs input (inactivity reset). |
| **2c** | (3) services (time, storage, power, audio) | Real apps + power need services; purge/AOD depend on them. |
| **2d** | (6) AOD + light-sleep | Needs INACTIVE (2b) + `hazel_power` (2c). |
| **2e** | (7) OTA external apps + app ABI | Capstone. Needs `hazel_storage` (2c) + a frozen ABI. |

---

## Phase 2a - AppManager core: input gating + navigation

### (5) Input routing/gating + HOME interception

**Problem:** input devices are global today; events reach whatever LVGL screen
is loaded regardless of app state. AppManager must deliver touch/gesture **only
to the frontmost app when ACTIVE**, and intercept HOME before any app.

**Design:**
- AppManager owns a single input funnel. Backends register their input device
  with AppManager (`hazel_input_register(indev)`), not directly with LVGL.
- An `lv_event`/indev filter checks `frontmost()->state == HAZEL_STATE_ACTIVE`
  on each event; INACTIVE/BACKGROUND events are dropped.
- HOME (a gesture - bottom-edge swipe-up - or a physical button, TBD) is
  intercepted by AppManager and calls `hazel_home()`; it never reaches apps.
- Portable: `hazel_input` interface in `include/hazel/input.h`; sim maps a key
  (e.g. `Esc` / `H`) to HOME; Zephyr maps the physical button + the swipe
  gesture from `hazel_input` (CST816T).

**Files:** `hazel/src/input.c`, `include/hazel/input.h`; hook into
`app_manager.c`. Sim: `hazel/sim/hazel_input_sim.c`.

**Sim test:** two-app test - `hazel_open(A)`, `hazel_open(B)`, press HOME ->
back to root; verify input only delivered to the ACTIVE app (a non-frontmost
app's button does not fire).

### (4) Per-app navigation

**Problem:** AppManager has the cross-app nav stack; apps have no in-app page
stack. The plan calls for `WKInterfaceController`-style hierarchical (push/pop),
modal (present/dismiss), and page-swipe (horizontal siblings).

**Design:**
- `hazel_page_t` = a page descriptor: `build(parent)`, `will_appear`,
  `did_disappear`, `destroy` callbacks + `user_ctx`. Distinct from app-level
  lifecycle (app-lifecycle.md §6).
- `hazel_nav_push(app, page)`, `hazel_nav_pop(app)` - per-app internal stack.
  Push tears down the current page's screen, builds the new one; pop reverses.
- Modal: `hazel_nav_present(app, page)` / `hazel_nav_dismiss(app)` - full-screen
  overlay owned by the presenting app.
- Page-swipe: `hazel_nav_set_pages(app, pages[])` binds a horizontal
  `lv_tileview`; swipe switches page (no push/pop).
- Appearance callbacks fire on push/pop and on app foreground/background so
  per-page setup/teardown is localized.

**Files:** `hazel/src/nav.c`, `include/hazel/nav.h`, `hazel_page_t` in `ui.h`
(or a new `page.h`).

**Sim test:** a 3-page drill-down app (Library -> Album -> Now Playing) with
back; a modal (Queue) presented/dismissed; verify appearance callbacks fire in
order.

---

## Phase 2b - Lifecycle completion: INACTIVE + SUSPENDED

### (2) (B) INACTIVE entry (overlay / dim / inactivity timeout)

**Problem:** only `ACTIVE <-> BACKGROUND` exists today; there is no path to
INACTIVE. The plan needs INACTIVE for overlay coverage and the pre-background
dim window.

**Design:**
- **Inactivity timeout:** AppManager arms a timer on `did_become_active`,
  reset on each input event. Fire 1 (default 8 s) -> `resign_active`
  (ACTIVE -> INACTIVE, dim). Fire 2 (default 15 s) -> `enter_background`
  (INACTIVE -> BACKGROUND). A tap during INACTIVE -> `did_become_active` (B').
- **Overlay:** a system overlay (notification / Control Center / app switcher)
  covering the frontmost calls `resign_active`; dismissing it calls
  `did_become_active`.
- Dim = render the frontmost screen at reduced cadence (<=1 fps) + lower
  backlight (via `hazel_power`, Phase 2c; stubbed in sim).
- Timers use `hazel_time` (Phase 2c) or `lv_timer` until then.

**Files:** `app_manager.c` (timer + transitions); overlay infra in a later
sub-phase (the overlay itself is a special "app").

**Sim test:** no input for 8 s -> INACTIVE (dim, <=1 fps), logs `ACTIVE->INACTIVE`;
another 7 s -> BACKGROUND; tap during INACTIVE -> ACTIVE.

### (1) SUSPENDED + memory-pressure / timeout purge

**Problem:** SUSPENDED is reserved; nothing purges. The plan needs BACKGROUND
apps to be purged (delegate freed, RAM reclaimed) under memory pressure or after
a retention window.

**Design:**
- AppManager tracks backgrounded apps with a `bg_since` timestamp + retained
  memory estimate.
- **Purge triggers:** (a) background-retention timeout (default e.g. 60 s);
  (b) memory pressure on `hazel_open`/`hazel_home` when the resident set
  (watch face + N most-recent) exceeds budget.
- Purge = call `on_terminate`, free `user_ctx` (or page it to PSRAM via
  `hazel_storage`), mark `SUSPENDED`. Next `hazel_open` of a SUSPENDED app =
  cold start (`on_create`).
- Resident policy: watch face + 1 most-recent app always resident; older ->
  SUSPENDED.

**Files:** `app_manager.c` (purge logic, retention timers, memory accounting).

**Sim test:** open 3 apps, go home; verify the oldest is SUSPENDED (its
`on_terminate` fired) and reopens cold.

---

## Phase 2c - System services

**Problem:** apps touch hardware directly today. The plan wants services that
own hardware and **survive app background/suspend** (so e.g. audio keeps
playing). This is also how "background work" works without a real OS
background slot (app-lifecycle.md §7).

**Design (common pattern):**
- Each service: portable interface `include/hazel/services/<name>.h` + a
  backend impl (`sim/<name>_sim.c`, `zephyr/<name>_zephyr.c`).
- Service registry: `hazel_service_get(id) -> handle`. Services are
  framework-owned (singletons), created at boot, destroyed at shutdown - not
  tied to app lifecycle.
- Apps acquire a handle in `on_create`, release in `on_terminate`. In
  `on_did_enter_background` they may **keep** the handle (e.g. leave audio
  playing); the service owns the hardware, so the app going BACKGROUND never
  cuts audio.

| Service | Owns | Survives app bg? | Sim backend |
|---|---|---|---|
| `hazel_time` | RTC / sys clock | yes | SDL ticks / host clock |
| `hazel_storage` | microSD on SPI3 + FS | yes | host FS (a dir) |
| `hazel_power` | backlight regulator + pm | n/a | stub (logs transitions) |
| `hazel_audio` | I2S1 + MAX98357 + codec | **yes** | SDL audio or stub |
| `hazel_display` | ST7789 + backlight | n/a | the SDL window (already) |
| `hazel_input` | CST816T I2C1 touch | n/a | SDL mouse (already) |

**Order:** `hazel_time` first (timers for 2b/2d depend on it), then `hazel_storage`
(needed by 2e), then `hazel_power` (needed by 2d), then `hazel_audio` (Music app).

**Files:** `hazel/src/services/{time,storage,power,audio}.c` + headers;
`sim/*_sim.c` + `zephyr/*_zephyr.c` backends. Each registered in AppManager
boot.

**Sim test:** a test app that starts "audio" (sim stub logs), goes BACKGROUND,
verifies the audio service is still "playing"; an `hazel_time` test for the
inactivity timers.

---

## Phase 2d - AOD + power / light-sleep

### (6) AOD snapshot + power / light-sleep

**Design:**
- **AOD (Always-On surrogate):** on INACTIVE, render a dimmed snapshot of the
  frontmost screen at <=0.25 Hz (no input, no animations). Implemented as a
  reduced cadence + backlight dim via `hazel_power`.
- **Light-sleep:** when no app is ACTIVE past the background timeout,
  `hazel_power` blanks the backlight (regulator off) and enters Zephyr
  light-sleep (`pm_state`); wake on touch. This is the "return to clock /
  suspend" analog.
- No full always-on watch face (Phase 2 scope); AOD = dimmed snapshot only.

**Files:** `hazel_power` Zephyr backend (regulator + `pm`), AOD cadence in
`app_manager.c` / `hazel_display`.

**Sim test:** INACTIVE -> AOD dim visual (log); background timeout -> "sleep"
(log + window dimmed); touch -> wake.

---

## Phase 2e - OTA external apps + app ABI (the capstone)

### watchOS model

- **Internal apps:** preinstalled, part of the system image, always present
  (some can be hidden). Cannot be uninstalled.
- **External apps:** installed dynamically (OTA), stored as bundles, run in a
  sandbox, can be uninstalled.

### Hazel model

- **Internal apps:** compiled into the firmware (current: `demo_app`, future
  Music app). Registered at compile time via a static `hazel_app_t` table.
  Always present. This is the existing model - no change.
- **External apps:** NOT in the firmware. OTA-downloaded as a **bundle**,
  stored in flash/PSRAM via `hazel_storage`, registered dynamically at boot
  (scan the app store on storage), run through the **same** lifecycle, and
  uninstallable (delete bundle + deregister).

### Execution model for external apps - options

ESP32-S3 has no MMU (no process isolation) and limited RAM (8 MB PSRAM).
Running arbitrary downloaded native code is hard and unsafe. Options:

| Option | Mechanism | Pros | Cons |
|---|---|---|---|
| **A. Data-driven (serialized pages + actions)** | External app = serialized DSL page tree (versioned) + declarative action set + asset bundle; a runtime interpreter renders it and routes events. | Safe (sandboxed by construction), simple storage, leverages the existing DSL/IR, no code loading. | Limited logic - handlers are a fixed action set (navigate, set-state, call-service), not arbitrary C. |
| **B. ELF module loading** | External app cross-compiled as a PIC ELF; a loader (esp32-elf-loader style) loads it into PSRAM, resolves `hazel_*` symbols, registers its `hazel_app_t`. | Full C apps, can use the hazel API directly. | Xtensa PIC is fiddly; loader complexity; **no isolation** (bad app = system crash); ABI/symbol versioning critical; code RAM. |
| **C. WASM (wasm3)** | External app compiled to WASM; a wasm runtime imports the hazel API. | Sandboxed, flexible, portable. | Runtime overhead (RAM/speed) on ESP32; toolchain complexity. |

**Decision (locked):** external apps are **ELF binaries (Option B) + a sandbox**.
External apps are cross-compiled as relocatable ELF modules; a loader loads them
into PSRAM, resolves a vetted `hazel_*` export table, and registers their
`hazel_app_t`. Option A (data-driven) is dropped - handlers are real C in the
module, so no separate action/handler protocol is needed (the "protocol" is just
the C ABI + the permission manifest).

### Sandbox mechanism

ESP32-S3 has **no MMU** -> no process isolation / hard sandbox. Realistic goal:
*constrained execution* (meaningful, not OS-grade). Four layers:

1. **API vetting (symbol sandbox).** The loader resolves **only** a vetted
   `hazel_*` export table. The module gets no libc file I/O, no raw hardware,
   no `malloc` (it uses a private arena). It can do only what `hazel_*` allows.
2. **Permission manifest.** The bundle declares which services/operations it
   may use (`audio: yes`, `storage: read-only`, `network: no`, ...). The runtime
   enforces per-call - an app without `audio` can't resolve `hazel_audio_*`.
3. **Resource caps.** Private heap arena (capped, can't fragment the system),
   private stack, per-app CPU watchdog (a hung app is killed, not the watch).
4. **MPU trapping.** ESP32-S3 memory-protection unit (IDF `esp_memprot` /
   Zephyr `CONFIG_MEMORY_PROTECTION`): module code executes only from its
   allocated PSRAM region; data accesses outside its arena + the allowed
   runtime region trap. Catches wild pointers; does **not** stop abuse of a
   permitted API.

Threat model: a buggy/trusted third-party app is contained; a determinedly
malicious one is *contained*, not defeated (no MMU). If a hard sandbox is ever
required, that's the one reason to reconsider WASM (Option C) - the VM gives
true isolation. ELF is "good enough + full C."

This is where **"app ABI"** becomes concrete:

### The app ABI (stable contract)

The ABI is the versioned contract between an app (internal or external ELF) and
the hazel runtime. All apps program against the same C ABI:

- **C ABI:** `hazel_app_t` + `hazel_app_delegate_t` vtable + the `hazel_*` C API
  (`hazel_init/open/home/back/run`, `hazel_view_create`,
  `hazel_label/row/button_create`, `hazel_bind_text`, future `hazel_nav_*`,
  services). Already defined for internal apps; **freeze + semver it** before
  opening to external apps - this is the export table the ELF loader resolves.
- **Module entry:** `const hazel_app_module_t *hazel_module_get(void)` returns
  the app descriptor + the ABI version the module was built against. The loader
  rejects an ABI mismatch at load.
- **Bundle manifest** (versioned): `id`, `name`, `version`, `min_runtime` (ABI
  semver), `permissions` (which services/calls it may use - enforced per-call),
  asset list.
- **Asset format:** images/fonts as descriptors resolved by the runtime (the
  module never touches flash directly).

Internal apps satisfy the same ABI statically (compiled in); external apps
satisfy it as a relocatable ELF loaded at runtime.

### OTA transport + lifecycle

- **Download:** app bundle fetched over WiFi and/or BLE (configurable, build or
  runtime) to a staging area in `hazel_storage`. Verify signature/hash.
- **Install:** atomic move to the app store; register in the app registry
  (scanned at boot).
- **Run:** external apps use the same `hazel_open` / lifecycle / nav / services
  as internal apps. The only difference is their pages come from the
  interpreter, not compiled C.
- **Uninstall:** delete the bundle + deregister. If currently running, force
  `on_terminate` first.
- **Sandboxing (Option A):** the action protocol + permission manifest bound
  what an external app can do (which services, which nav targets). No raw
  hardware access.

**Files:** `hazel/src/app_registry.c` (internal + external registry),
`hazel/src/app_bundle.c` (manifest parse + version/permission check),
`hazel/src/app_loader.c` (relocatable ELF loader: segments into PSRAM,
relocations, vetted `hazel_*` symbol resolution, MPU region setup, resource
caps), `hazel/src/app_sandbox.c` (per-call permission enforcement + CPU/heap
watchdog), `hazel/services/storage` (bundle store), `hazel/services/ota`
(configurable WiFi/BLE transport - hardware, sim stub). External-app build:
a separate CMake target producing a relocatable `.elf` module against the
versioned hazel export table.

**Sim test:** "install" a bundle (copy a module `.elf` into the sim storage
dir), boot, `hazel_open` it, verify it renders + a handler fires; exercise the
permission gate (deny a service the manifest didn't grant); uninstall, verify
it's gone. (ELF loading on the sim host is a host `dlopen`-equivalent for
testing the registry/permission/lifecycle path; the ESP32 ELF+MPU path is
verified on hardware.)

---

## What's testable on the PC sim vs hardware-only

| Item | Sim-testable? | Hardware-only parts |
|---|---|---|
| (5) input gating + HOME | yes (key -> HOME) | physical button, swipe gesture |
| (4) navigation | yes | - |
| (2) INACTIVE/dim | yes (timers, dim visual) | backlight dim level |
| (1) SUSPENDED/purge | yes (memory accounting sim) | real memory pressure |
| (3) services | time/storage/audio(power-stub) sim | real I2S, SD, regulator, RTC |
| (6) AOD + sleep | yes (visual + logs) | real pm/light-sleep, regulator |
| (7) OTA external apps | yes (install = copy file; interp) | real WiFi/BLE transport, flash store |

So the bulk of every phase can be developed sim-first; hardware ports are the
last step of each.

## Decisions

1. **HOME trigger:** no physical button planned; left open. Sim uses a key
   (e.g. `Esc`/`H`) for testing; the hardware trigger is deferred (swipe gesture
   or future button). Does not block Phase 2a. (Phase 2a)
2. **External-app execution model:** **ELF binary + sandbox** (Option B). Data-
   driven (A) dropped; WASM (C) retained as the fallback if a hard sandbox is
   ever required. (Phase 2e)
3. ~~Action/handler protocol~~ - **N/A** with ELF: handlers are C functions in
   the module calling the `hazel_*` API. The contract is the C ABI + the
   permission manifest.
4. **OTA transport:** **configurable** (WiFi and/or BLE), decided at build or
   runtime. Signature scheme TBD with the transport work. (Phase 2e)
5. **SUSPENDED retention (proposed defaults, confirm):** resident set =
   watch face + 1 most-recent app; retention timeout = 60 s; under memory
   pressure, purge oldest BACKGROUND apps regardless. (Phase 2b)

## Remaining open items

- HOME hardware trigger (deferred).
- Sandbox signature/identity scheme for bundles (pairs with #4).
- SUSPENDED retention numbers (confirm the proposed defaults).
- Per-service permission granularity (which `hazel_*` calls are gated, and how).

## Suggested first step

Phase 2a is the foundation (input gating + per-app navigation), fully
sim-testable, no new hardware deps. Start there: it unblocks real multi-page
apps and makes the sim a meaningful testbed for the lifecycle work in 2b.
