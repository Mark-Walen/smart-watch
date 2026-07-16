# Hazel Watch — App UI Lifecycle

Design spec for an Apple-watchOS-inspired application lifecycle running on
ESP32-S3 + Zephyr + LVGL. This is the framework ("Hazel OS") that every app —
starting with the Music app — is built on.

## 1. Goals & philosophy

We borrow the **watchOS app life-cycle model** (5 states, delegate callbacks,
frontmost/background distinction, page-based navigation) because it is the
best-fit mental model for a wrist-worn, battery-constrained, single-display
device. We adapt it to the embedded reality of ESP32-S3:

| watchOS concept | Hazel adaptation |
|---|---|
| Process suspension / purge | App delegate freed + LVGL screen destroyed; RAM reclaimed. |
| Background execution time | Cooperative: apps keep running only via registered **system services** (e.g. Audio), not arbitrary code. |
| Wrist-down → Inactive | No wrist sensor → **inactivity timeout** (configurable, default 8 s dim → 15 s background). |
| Digital Crown | Not present → **vertical swipe**. HOME = physical button (planned); temp = bottom-edge swipe-up. |
| Always-On display | Phase 1: dimmed snapshot of the frontmost app on INACTIVE (AOD surrogate), ≤ 0.25 Hz refresh. |
| App Switcher / Dock | Keep the **most recent** app + the watch face resident; others are SUSPENDED. |

Non-goals (Phase 1): multi-process isolation, true preemptive background apps,
complications on a watch face, extended runtime sessions. The framework is
single-threaded over `lv_task_handler()`; "background" means *retained state
without a screen*, not a parallel thread.

## 2. The five states

Identical names to watchOS so the mental model transfers directly.

| State | Screen object | Input | Rendering | Delegate retained? |
|---|---|---|---|---|
| **NOT_RUNNING** | none | — | — | no |
| **INACTIVE** | exists, may be visible | **gated off** | reduced (≤ 1 fps) | yes |
| **ACTIVE** | exists, frontmost | **on** | full (30 fps cap) | yes |
| **BACKGROUND** | **destroyed** | off | none | **yes** (fast resume) |
| **SUSPENDED** | none | off | none | no (purged) |

- **NOT_RUNNING** — app has never launched, or was purged. Re-launch starts
  fresh from `on_create()`.
- **INACTIVE** — app's screen is the top of the navigation stack but is not
  receiving touch. Entered during launch transition, when a system overlay
  (notification / Control Center / app switcher) covers it, or during the
  pre-background dim window. UI may stay visible; animations should pause.
- **ACTIVE** — frontmost, receiving touch/gesture input, full refresh. The
  normal on-wrist state.
- **BACKGROUND** — user returned to the watch face or opened another app.
  The app's LVGL screen is deleted to free RAM and refresh budget, but the
  delegate (and any registered service handles, e.g. an active audio queue)
  is kept so resume is instant and stateful.
- **SUSPENDED** — delegate freed. Used under memory pressure or after an app
  has been backgrounded past the retention window. Next launch = cold start.

## 3. State machine

```
                         (A) launch
   NOT_RUNNING ─────────────────────────► INACTIVE ───────► ACTIVE
        ▲                                       ▲               │
        │                                       │               │ (B)
        │                                       └───────────────┘
        │                                       resign/become
        │
        │   (C) bg/fg
        │     ┌──────────────────────────────────────┐
        │     │                                      │
        │     ▼                                      │
        │   BACKGROUND ◄───────────────────────── INACTIVE
        │     │                                      ▲
        │     │ memory pressure / timeout            │
        │     ▼                                      │
        └─ SUSPENDED                            (C) return to fg
```

Three transition families, matching watchOS:

- **(A) Launch** — `NOT_RUNNING → INACTIVE → ACTIVE`.
- **(B) Active ⇄ Inactive** — input gating, e.g. overlay shown/hidden, dim window.
- **(C) Foreground ⇄ Background** — leaving/returning to the app.

`SUSPENDED` is reached only from `BACKGROUND`; the system never suspends an
active or inactive app directly.

## 4. AppDelegate interface

Every app is a `hazel_app` with a delegate of function pointers. Callbacks
mirror watchOS extension-delegate names, adapted to C.

```c
typedef enum {
    HAZEL_STATE_NOT_RUNNING = 0,
    HAZEL_STATE_INACTIVE,
    HAZEL_STATE_ACTIVE,
    HAZEL_STATE_BACKGROUND,
    HAZEL_STATE_SUSPENDED,
} hazel_app_state_t;

typedef struct hazel_app hazel_app_t;

typedef struct {
    /* (A) launch: build initial screen, load resources. Called once per
     * cold start. Must create the app's root screen and assign app->root. */
    void (*on_create)(hazel_app_t *app);

    /* (C) returning to foreground from BACKGROUND. Rebuild screen from
     * retained state. */
    void (*on_will_enter_foreground)(hazel_app_t *app);
    /* (B) about to become ACTIVE / receive input. Refresh dynamic UI. */
    void (*on_did_become_active)(hazel_app_t *app);

    /* (B) about to leave ACTIVE. Pause animations, quiet battery-heavy work. */
    void (*on_will_resign_active)(hazel_app_t *app);
    /* (C) entering BACKGROUND. Screen will be destroyed after this returns;
     * save restore state, but keep any service work (e.g. audio) running. */
    void (*on_did_enter_background)(hazel_app_t *app);

    /* Purge: about to be destroyed. Stop services, free resources. */
    void (*on_terminate)(hazel_app_t *app);
} hazel_app_delegate_t;

struct hazel_app {
    const char             *id;        /* stable id, e.g. "music" */
    const hazel_app_delegate_t *delegate;
    hazel_app_state_t       state;
    lv_obj_t               *root;      /* app's LVGL screen; NULL when background */
    void                   *user_ctx;  /* app-private retained state */
    /* framework-private fields follow ... */
};
```

Callback ordering for each transition (guaranteed by AppManager):

```
(A) launch:
    on_create()  ->  on_will_enter_foreground()  ->  on_did_become_active()
    state: NOT_RUNNING -> INACTIVE -> ACTIVE

(B) ACTIVE -> INACTIVE (overlay / dim):
    on_will_resign_active()
    state: ACTIVE -> INACTIVE
(B') INACTIVE -> ACTIVE:
    on_did_become_active()
    state: INACTIVE -> ACTIVE

(C) INACTIVE -> BACKGROUND (user goes home / opens other app):
    on_did_enter_background()   then LVGL screen destroyed, app->root = NULL
    state: INACTIVE -> BACKGROUND
(C') BACKGROUND -> INACTIVE (returning):
    on_will_enter_foreground()  then screen rebuilt by app
    state: BACKGROUND -> INACTIVE   (-> ACTIVE via B')

purge:
    on_terminate()
    state: * -> NOT_RUNNING
```

Rule: an app **never** touches `lv_obj_t *` objects in `on_did_enter_background`
after it returns (they are gone). It must re-create them in
`on_will_enter_foreground`. Retain only plain data in `user_ctx`.

## 5. AppManager

The system component that owns the lifecycle. Responsibilities:

1. **Navigation stack** — a stack of `hazel_app_t *`. Top = frontmost.
   - `hazel_open(app)` — push a new app (current goes BACKGROUND).
   - `hazel_home()` — pop to the watch face (current goes BACKGROUND).
   - `hazel_back()` — pop one level (used by back gesture/button).
2. **Input routing** — touch/gesture events are delivered **only** to the
   top app when it is ACTIVE. INACTIVE/BACKGROUND apps receive none. The
   HOME gesture/button is intercepted by AppManager and never reaches apps.
3. **Rendering cadence** — drives `lv_task_handler()`:
   - ACTIVE frontmost: tick every ~5 ms (≤ 30 fps).
   - INACTIVE: tick every ~1000 ms (overlay animations handled by overlay).
   - BACKGROUND/SUSPENDED: display blanked or AOD snapshot; tick paused.
4. **Memory policy** — keep resident: the watch face + the single most
   recently used app. Anything older is moved SUSPENDED on the next
   `hazel_open`/`hazel_home`. PSRAM holds retained `user_ctx`; LVGL screens
   live in internal RAM and are always destroyed on BACKGROUND.
5. **Power** — when no app is ACTIVE for the background timeout, blank the
   backlight (regulator off) and enter light-sleep; wake on touch. This is
   the analog of "return to clock / suspend".

## 6. Navigation model

Borrowed from `WKInterfaceController`'s three modes:

- **Hierarchical (push / pop)** — drill-down (Library → Album → Now Playing).
  Back = pop. Implemented as a per-app internal page stack; the app's
  `on_create` builds the root page.
- **Modal (present / dismiss)** — covers the current app full-screen
  (Queue, Search). Dismiss returns to caller. Modals are owned by the
  presenting app, not a separate app.
- **Page swipe (horizontal)** — optional sibling pages within one app
  (e.g. Library ↔ Downloaded). Horizontal swipe gesture switches page;
  no push/pop.

Apps manage their own internal page stack via helpers:
`hazel_nav_push(app, page)`, `hazel_nav_pop(app)`. Pages emit appearance
callbacks (`on_page_will_appear` / `on_page_did_disappear`) distinct from the
app-level lifecycle, so per-page setup/teardown is localized.

## 7. System services

Apps do **not** touch hardware directly. They go through services so that
work can survive the app's BACKGROUND/SUSPENDED transitions (this is how
"background audio" works without a real OS background slot):

| Service | Owns hardware | Survives app background? | Used by Music app |
|---|---|---|---|
| `hazel_audio` | I2S1 + MAX98357 + codec | **yes** — playback continues | yes (core) |
| `hazel_storage` | microSD on SPI3 + FS | yes | yes (library) |
| `hazel_display` | ST7789 + backlight regulator | n/a | indirect |
| `hazel_input` | CST816T I2C1 touch | n/a | indirect |
| `hazel_power` | light/deep sleep, wake | n/a | indirect |
| `hazel_time` | RTC / sys clock | yes | yes (timestamps) |

Contract pattern: an app acquires a service handle in `on_create`, releases
in `on_terminate`. In `on_did_enter_background` it may **keep** the handle
(e.g. leave audio playing); in `on_terminate` it must release. The service —
not the app — owns the I2S/SD hardware, so an app going BACKGROUND never
cuts audio.

## 8. LVGL mapping

- One **screen** (`lv_obj_t *`, `lv_scr_act()`-compatible) per frontmost app,
  set via `lv_disp_load_scr(app->root)`.
- **Input devices** (touch pointer) are registered once globally; AppManager
  filters events to the active app's screen by checking `app->state ==
  HAZEL_STATE_ACTIVE` and routing to the screen's group.
- **Groups** for focus: one default group per app so keypad/encoder-style
  navigation (future) and focus tracking stay scoped.
- **Tick**: `hazel_display` runs a Zephyr workqueue / system work queue
  calling `lv_tick_inc()` + `lv_task_handler()` at the cadence in §5.3.
- **Assets**: per-app, compiled in via `CMakeLists.txt` (as the music demo
  already does). Screens are rebuilt on foreground, so images are
  descriptors, not live objects, across background.

## 9. Hardware-specific adaptations

- **No wrist sensor** → INACTIVE is entered by inactivity timeout, not
  wrist-down. A tap re-activates immediately (B').
- **No Digital Crown** → volume & vertical scroll = vertical swipe gesture
  on touch. HOME = long-press top of screen or a physical button (TBD).
- **GPIO6 speaker/mic conflict** → only one audio path at a time. `hazel_audio`
  refuses to start the mic while speaker is active and vice-versa. The Music
  app exclusively uses the speaker; the mic service is inert while Music runs.
- **Backlight** is a `regulator-fixed` on GPIO46; `hazel_power` toggles it on
  ACTIVE/INACTIVE(AOD) and off in BACKGROUND/SUSPENDED (already needs
  `CONFIG_REGULATOR=y`).
- **PSRAM (8 MB octal)** is where retained `user_ctx` and decoded cover-art
  buffers live; LVGL widgets stay in internal RAM.

## 10. Differences from watchOS (summary)

Kept: 5-state model, delegate callbacks, frontmost/background distinction,
hierarchical+modal+page navigation, service-based background work, "keep most
recent app resident" memory policy.

Dropped/simplified: no process isolation, no arbitrary background code, no
extended runtime sessions, no complications (Phase 2). AOD = dimmed snapshot
only (no full always-on watch face). No real Digital Crown. Background =
retained state + service-owned work, nothing more.

## 11. Reference

- Apple, *Working with the watchOS app life cycle* —
  https://developer.apple.com/documentation/watchkit/working-with-the-watchos-app-life-cycle
- Apple, *Handling Common State Transitions* —
  https://developer.apple.com/documentation/watchkit/handling-common-state-transitions
- Apple, *Life cycles* —
  https://developer.apple.com/documentation/WatchKit/life-cycles
