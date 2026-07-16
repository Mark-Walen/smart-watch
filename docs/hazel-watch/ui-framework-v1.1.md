# Hazel Watch - UI Framework Design

Research & design for a SwiftUI-inspired UI framework on top of LVGL for
ESP32-S3 + Zephyr. This doc evaluates approaches and locks the direction.

**Status:** DESIGN (not yet implemented)

**Version:** 1.1 - Python DSL as the interim authoring frontend; `.hsx` +
a C/Rust generator is the long-term target (section 7.6). Supersedes the
earlier v1.0 design (now removed).

**LVGL version:** 9.6.0 - `LV_USE_OBSERVER` is already enabled in `prj.conf`.

## 1. Problem statement

We have LVGL as the rendering backend. Writing raw LVGL C is:

- **Verbose** - a single label requires `lv_obj_t *obj =
  lv_label_create(parent); lv_label_set_text(obj, "..."); lv_obj_set_pos(obj,
  ...);` - 5+ lines per widget.
- **Procedural** - state mutations (e.g. "now playing" vs "paused") require
  manual widget-by-widget updates scattered across callbacks.
- **Hard to review** - the UI structure is buried in imperative code. You
  can't glance at a file and see the view tree.

We want something **SwiftUI-like**: declare the view tree and its
state-dependencies once, and let the framework diff-and-render.

The question: **what's the best approach for a Zephyr/ESP32 embedded target
with no C++ stdlib, no dynamic dispatch, and 8 MB PSRAM?**

## 2. Approaches evaluated

### 2.1 SquareLine Studio (and similar GUI builders)

Commercial GUI builder for LVGL. Generates C code from a drag-and-drop editor.

| Pros | Cons |
|---|---|
| WYSIWYG editor | **Closed source** - the free tier is limited |
| Generates LVGL C directly | Generated code is **read-only** in practice (can't hand-edit) |
| Already integrated with LVGL | Doesn't help with state management or lifecycle |
| | Vendor lock-in; can't version-control the design file meaningfully |
| | **No SwiftUI-like reactivity** - it's a static layout tool |

**Verdict:** Not what we want. We're building a framework, not using a GUI
builder.

### 2.2 Python DSL (SwiftUI-like) -> C code generation

A DSL hosted in **Python** - pages, components, and styles are Python
modules. A small generator imports them and emits `.c`/`.h` targeting the
Hazel runtime. Python is the host language (the same model SwiftUI uses
with Swift, Compose with Kotlin, React with JS): the DSL *is* a real
language with builder sugar, not a data file.

Python is **already a hard build dependency of Zephyr** (`west`, Kconfig,
devicetree are all Python), so this adds no new toolchain - unlike a
custom grammar (which needs a parser) or Node/Rust (which need a new
runtime). The DSL gets full script power: loops, functions, composition,
style inheritance - things a static data format cannot do.

```python
# apps/music/pages/now_playing.page.py
from hazel.dsl import Page, Image, Label, Button, Row, bind

class NowPlaying(Page):
    """Now Playing screen."""
    state = [("playback", "hazel_playback_t")]   # external struct, by C type name

    def body(self):
        Image(bind.playback.current_track.cover_path,
              size=(180, 180), style="album")
        Label(bind.playback.current_track.title, style="title")
        with Row(style="transport"):
            Button(icon="prev",  on_click="hazel_audio_skip",  args=(-1,))
            Button(icon="pause", on_click="hazel_audio_toggle",
                   visible=bind.playback.playing)
            Button(icon="play",  on_click="hazel_audio_toggle",
                   hidden=bind.playback.playing)
            Button(icon="next",  on_click="hazel_audio_skip",  args=(1,))
```

The generator walks `Page`/`Component` subclasses and emits:

```c
// generated/now_playing.h
lv_obj_t *hazel_now_playing_create(lv_obj_t *parent);
// generated/now_playing.c - widget creation + hazel_bind_* registration
```

| Pros | Cons |
|---|---|
| **SwiftUI-like** - declare the view tree, not imperative calls | Two artifacts per screen (`.page.py` + generated `.c`) |
| **No new toolchain** - Python already in the Zephyr build | The generator is code to write and maintain (small, bounded) |
| Full script power: composition, loops, style inheritance | Python is dynamic; mitigate with type hints + pyright |
| State binding is compiled (`bind.x.y` -> C field accessor), not interpreted | Debugging generated C means reading the generator's output |
| Build-time validation (missing style, bad bind path) | |
| Git-friendly (Python diffs are clean) | |

### 2.3 C macros + X-macro DSL (pure C, no Python)

Define views using C macros and X-macro tables. A "DSL in C" - no external
tooling needed.

```c
/* now_playing.c */
HAZEL_VIEW(now_playing) {
    HAZEL_IMAGE(cover_art, 180, 180)
        .align(ALIGN_CENTER)
        .bind_src(app->cover_path);

    HAZEL_LABEL(title_label)
        .align(ALIGN_TOP_MID)
        .bind_text(app->current_track.title);

    HAZEL_BUTTON(play_pause_btn, PLAY_PAUSE_ICON)
        .bind_visible(app->playing);
}
```

Compiles to regular C. The macros expand to widget-creation functions +
update-diff logic. State changes trigger targeted LVGL updates (set text,
toggle visibility), not full screen rebuilds.

| Pros | Cons |
|---|---|
| **No external tooling** - just a C compiler | Macros can be opaque (hard to debug with `-E`) |
| **Single language** - the DSL *is* C | Limited expressiveness vs a real language |
| State binding is first-class (`.bind_*` is compiled, not interpreted) | You're inventing a macro language; edge cases multiply |
| Fast edit-compile-flash cycle | Error messages from macro expansion are brutal |
| Git-friendly (it's just `.c`) | |

### 2.4 C + runtime view builder (lvgl-only, no DSL)

Skip the DSL entirely. Build a thin C runtime library with helper functions
that reduce boilerplate and a state->widget binding system.

```c
/* now_playing.c */
static hazel_view_t *now_playing_create(hazel_app_t *app) {
    hazel_view_t *view = hazel_view_create(lv_scr_act());

    view->cover = hazel_image_create(view->root, 180, 180, ALIGN_CENTER);
    view->title = hazel_label_create(view->root, "", ALIGN_TOP_MID);
    view->play_btn = hazel_icon_button_create(view->root, ICON_PLAY_PAUSE);

    /* Bind state -> widget updates (called by framework on state change) */
    hazel_bind(view, app->playback, HAZEL_BINDING_PLAYBACK, now_playing_update);
    return view;
}

static void now_playing_update(hazel_view_t *view, hazel_playback_t *pb) {
    hazel_image_set_src(view->cover, pb->current_track.cover_path);
    hazel_label_set_text(view->title, pb->current_track.title);
    hazel_icon_button_set_icon(view->play_btn,
        pb->playing ? ICON_PAUSE : ICON_PLAY);
}
```

| Pros | Cons |
|---|---|
| **Zero tooling** - it's just C | More lines of code than a DSL |
| **Fully debuggable** - step through with GDB | No visual preview (but neither do the others) |
| **Predictable** - no code-gen surprises | Less "declarative feel" |
| **Fastest compile** - no Python step | |
| State management is explicit and traceable | |
| Can be incrementally adopted | |

### 2.5 lvgl-gen / LVGL's own `lv_ui` (LVGL 9.x)

LVGL 9 introduced `lv_ui` - a declarative-ish builder API in C. It's not
SwiftUI but it's the most "official" way to reduce boilerplate.

```c
lv_obj_t *btn = lv_button_create(lv_scr_act());
lv_obj_set_size(btn, 100, 50);
lv_obj_align(btn, LV_ALIGN_CENTER, 0, 0);
```

Still procedural. LVGL 9 also has `lv_observer` for reactive bindings
(`lv_label_bind_text(obj, &some_value, "%d")`) - this is relevant and we
should use it.

## 3. LVGL 9.6 reactive binding API (already available)

Our build (LVGL 9.6.0) has `CONFIG_LV_USE_OBSERVER=y`. This is the
foundation - we don't need to build our own reactive layer from scratch.

### 3.1 Core concepts

- **`lv_subject_t`** - an observable value holder. Types: INT, FLOAT, STRING,
  POINTER, COLOR, GROUP (composite). Has `.value`, `.prev_value`, and a linked
  list of observers. Notifies observers automatically on change.
- **`lv_observer_t`** - a subscriber callback registered on a subject. Fires
  when the subject's value changes. Can be auto-scoped to a widget (deleted
  when the widget is deleted via `lv_subject_add_observer_obj`).

### 3.2 Widget bind functions (LVGL native)

These create observers that auto-update widget properties when the subject
changes. All return `lv_observer_t *`:

| Function | Widget | Binds |
|---|---|---|
| `lv_label_bind_text(obj, subject, fmt)` | Label | Text (with optional printf format) |
| `lv_image_bind_src(obj, subject)` | Image | Image source pointer |
| `lv_bar_bind_value(obj, subject)` | Bar | Bar value (int) |
| `lv_slider_bind_value(obj, subject)` | Slider | Slider value (int) |
| `lv_arc_bind_value(obj, subject)` | Arc | Arc value (int) |
| `lv_dropdown_bind_value(obj, subject)` | Dropdown | Selected index (int) |
| `lv_roller_bind_value(obj, subject)` | Roller | Selected index (int) |

### 3.3 Conditional flag/state bindings

These toggle widget flags/states based on subject value comparisons:

| Function | Condition |
|---|---|
| `lv_obj_bind_flag_if_eq(obj, subj, flag, ref)` | Show/hide based on `value == ref` |
| `lv_obj_bind_flag_if_not_eq(obj, subj, flag, ref)` | `value != ref` |
| `lv_obj_bind_flag_if_gt(obj, subj, flag, ref)` | `value > ref` |
| `lv_obj_bind_flag_if_ge(obj, subj, flag, ref)` | `value >= ref` |
| `lv_obj_bind_flag_if_lt(obj, subj, flag, ref)` | `value < ref` |
| `lv_obj_bind_flag_if_le(obj, subj, flag, ref)` | `value <= ref` |
| `lv_obj_bind_state_if_eq(obj, subj, state, ref)` | State version |
| ... | (full matrix: state × {eq, not_eq, gt, ge, lt, le}) |

### 3.4 What's missing (Hazel fills these gaps)

LVGL's built-in bindings are per-widget but don't cover:

- **Pause/resume** - no lifecycle-aware observer suppression. Hazel wraps
  `lv_subject_t` with a `hazel_subject_t` that supports `hazel_subject_pause()`
  / `hazel_subject_resume()` (called by AppManager on INACTIVE <-> ACTIVE).
- **Composite state** - no GROUP-based binding that maps a struct to a
  screen's full widget tree. Hazel's `hazel_view_t` + `hazel_binding` fills
  this gap.
- **Animations** - no declarative animation binding. Hazel adds
  `hazel_anim_bind()` for simple property animations (pulse, fade, slide)
  tied to subject state.
- **Custom widget bindings** - e.g., a "now playing" composite widget that
  binds to `hazel_playback_t`. Hazel components can register custom bind
  observers that call multiple LVGL updates from a single subject change.

### 3.5 How Hazel wraps it

```c
/* Hazel subject - thin wrapper around lv_subject_t with lifecycle */
typedef struct {
    lv_subject_t  subject;      // the LVGL subject
    bool          paused;       // suppress observer notifications
    uint32_t      pending : 1;  // dirty flag - flush on resume
} hazel_subject_t;

/* Hazel binding - connects a Hazel subject to a widget update function */
typedef void (*hazel_binding_update_cb)(lv_obj_t *obj, lv_subject_t *subj, void *user_data);

typedef struct {
    lv_observer_t *observer;
    lv_obj_t      *widget;
    hazel_binding_update_cb update_cb;
    void          *user_data;
    bool           paused;
} hazel_binding_t;
```

The Hazel binding layer intercepts observer callbacks: when `paused` is true
(app INACTIVE/BACKGROUND), it marks `pending` and suppresses the LVGL update.
When resumed (app ACTIVE), it flushes all pending bindings at once - one
screen update instead of N incremental ones.

## 4. Recommendation: Approach 2.2 (Python DSL) over the Hazel runtime

**Build the Python DSL (section 2.2) now, targeting a thin Hazel C
runtime.** The DSL is the authoring layer; the runtime is the stable
compile target. The two are built together, but the runtime API stays
small and stable so the DSL can evolve on top of it.

1. **No toolchain cost.** Python is already required by the Zephyr build.
   A custom-grammar DSL would need a parser; a Node or Rust DSL would need
   a new runtime. Python-as-DSL is free - the same CMake/Python path
   devicetree already uses.

2. **SwiftUI-like authoring, now.** The whole point of this framework is
   declarative view trees. A DSL gives that from day one; deferring it
   meant writing screens in imperative C first, then translating. Better
   to design the authoring surface up front.

3. **The runtime stays stable; the DSL sits on top.** The DSL targets a
   small, fixed runtime API (create / bind / destroy). Any screen can be
   hand-written in C against the same API if it fights the DSL - the DSL
   is a productivity layer, not a dependency.

4. **LVGL 9 `lv_observer` already gives reactivity.** The runtime wraps
   it in a Hazel binding layer that knows app lifecycle (pause on
   INACTIVE, flush on ACTIVE). The DSL `bind.*` references compile to
   calls into this layer.

5. **Styles need a real language.** Style inheritance, mixins, and
   parametric styles are natural in Python and painful with C macros.
   This alone justifies the script approach.

### What "runtime library" means concretely

The Hazel UI framework is a set of C modules under `src/hazel/ui/`:

```
src/hazel/ui/
  hazel_view.h        - view base type, lifecycle, binding
  hazel_view.c
  hazel_components.h  - pre-styled watch components (list row, button, slider, etc.)
  hazel_components.c
  hazel_nav.h         - per-app page stack (push/pop/modal/page-swipe)
  hazel_nav.c
  hazel_binding.h     - state->widget binding (thin wrapper over lv_observer)
  hazel_binding.c
```

Key design decisions:

- **`hazel_view_t`** - a struct representing one "page" (screen content).
  Has `create(parent)`, `update(state)`, `destroy()`. The framework calls
  these at the right lifecycle moments.

- **`hazel_component_*`** - factory functions for watch-sized widgets:
  `hazel_list_row_create()`, `hazel_album_art_create()`,
  `hazel_progress_bar_create()`, `hazel_icon_button_create()`. These are
  pre-styled for 240x284 and feel native to the watch.

- **`hazel_binding`** - wraps `lv_observer` so that:
  - Bindings auto-pause when app is INACTIVE/BACKGROUND.
  - Bindings auto-resume when app becomes ACTIVE.
  - Memory is managed (observer removed on view destroy).

- **`hazel_nav`** - per-app page stack implementing hierarchical push/pop,
  modal present/dismiss, and horizontal page-swipe. Each page is a
  `hazel_view_t`. The nav emits `on_page_will_appear` / `on_page_did_disappear`
  callbacks (distinct from app lifecycle - see section 6 of app-lifecycle.md).

### State binding example (target API)

```c
/* In now_playing_create(): */
hazel_bind_text(view->title_label, &pb->current_track.title);
hazel_bind_src(view->cover_image, &pb->current_track.cover_path);
hazel_bind_visible_cond(view->play_btn, &pb->playing, HAZEL_COND_EQ, true);
hazel_bind_visible_cond(view->pause_btn, &pb->playing, HAZEL_COND_EQ, false);
hazel_bind_bar_value(view->progress_bar, &pb->position_ms, &pb->duration_ms);
```

The binding system registers `lv_observer` callbacks. When the app is
INACTIVE, the framework suppresses observer notifications (no wasted
redraws). On `on_did_become_active`, it flushes all bindings once.

## 5. Component library - the "SwiftUI View" equivalent

In SwiftUI, you compose `Text`, `Image`, `Button`, `List`, etc. We build an
analogous set of **Hazel components** - LVGL widgets pre-styled for a 40 mm
watch (240x284). Every component:

- Uses the watch's font scale (Montserrat 12-24).
- Respects the 30 fps cap.
- Handles touch via `hazel_input` (so AppManager can gate input).
- Supports `.bind_*` for reactive state.

Initial component set (Phase 1):

| Hazel component | LVGL widget(s) | Watch adaptation |
|---|---|---|
| `hazel_label` | `lv_label` | font-ramp: title 22, body 16, caption 12 |
| `hazel_image` | `lv_image` | RGB565 swapped, 200x200 max |
| `hazel_button` | `lv_button` + `lv_label` | 44x44 min touch target |
| `hazel_list_row` | `lv_button` + `lv_label` + `lv_image` | 44 px height, leading icon, title + subtitle |
| `hazel_progress_bar` | `lv_bar` | 4 px height, rounded, scrub target |
| `hazel_slider` | `lv_slider` | volume slider, vertical orientation |
| `hazel_toggle` | `lv_button` + state | shuffle/repeat toggles |
| `hazel_header` | `lv_label` + back chevron | system status bar area |

All components take a `hazel_style_t` enum for context-appropriate theming
(dark background = default, light = notifications).

## 6. Why a Python DSL now (not deferred)

This doc earlier argued for deferring the DSL until the runtime API
stabilized. We are reversing that: the DSL is in scope for Phase 1, but
**intentionally scoped** to pages, components, and styles. The original
deferral concerns, revisited:

1. **"API isn't stable yet."** Split the API in two: a *thin runtime*
   (create / bind / destroy) that stays stable, and the *authoring DSL*
   that can churn freely. The DSL targets only the runtime surface, so an
   evolving DSL doesn't destabilize the runtime - and a stable runtime
   doesn't freeze the DSL. They decouple cleanly.

2. **"Build complexity."** This was the real blocker - and it dissolves
   with Python-as-host. No schema validator, no line-mapping step: the DSL
   files are Python modules the generator imports, so Python's own import
   plus the generator's checks *are* the validation, and tracebacks already
   point at source lines. The generator plugs into CMake exactly like
   devicetree generation. No new toolchain.

3. **"Debugging friction."** Generated C is readable and each block
   carries a `/* src: <file>:<line> */` comment mapping back to the DSL.
   Any screen that fights the DSL can be hand-written in C against the
   same runtime API - the DSL is opt-in per screen, not a walled garden.
   The generator itself is small: walk classes, emit C.

**Out of scope for the current stage** (kept simple by design): animation
bindings, ternary/expression bindings, modal/nav DSL, and layout
expressions. These slot in later behind the same `bind.*` and `Style`
mechanisms without changing the page/component model.

## 7. DSL specification (current stage)

Scope: **pages, components, styles**. The design is layered so the
authoring syntax is NOT deeply bound to Python:

```
authoring frontend  ->  semantic model  ->  generator  ->  Hazel C runtime
.page.py / .hsx         (host-agnostic       Python now;       (section 4)
                         IR: page tree,      C or Rust later
                         styles, bind paths)
```

The **semantic model** is the stable contract: a page is a tree of typed
nodes (props, children, bindings, style refs); a component is a reusable
parametric page; a style is a named property bundle with inheritance; a
binding is a typed field path. Python is the **interim** authoring
frontend and generator (`scripts/hazel_ui_gen.py`, run from CMake) - both
swappable later (section 7.6) without touching the semantic model or the
runtime. The subsections below use the Python frontend to specify the
model concretely.

### 7.1 Pages

A page is a `Page` subclass with a `body()` method - the SwiftUI
`struct X: View { var body }` analogue. `state` names the external structs
the page binds to (by C type name; not redefined here).

```python
# apps/music/pages/now_playing.page.py
from hazel.dsl import Page, Image, Label, Button, Row, bind

class NowPlaying(Page):
    state = [("playback", "hazel_playback_t")]

    def body(self):
        Image(bind.playback.current_track.cover_path,
              size=(180, 180), style="album")
        Label(bind.playback.current_track.title, style="title")
        with Row(style="transport"):
            Button(icon="prev",  on_click="hazel_audio_skip",  args=(-1,))
            Button(icon="pause", on_click="hazel_audio_toggle",
                   visible=bind.playback.playing)
            Button(icon="play",  on_click="hazel_audio_toggle",
                   hidden=bind.playback.playing)
            Button(icon="next",  on_click="hazel_audio_skip",  args=(1,))
```

Container widgets (`Row`, `Col`, `Stack`) take children via `with` blocks -
Python's closest equivalent to Swift's trailing-closure view builders.

### 7.2 Components

A reusable view is a `Component` subclass with declared `props` and a
`body()` - the SwiftUI `View` struct analogue. Components compose into
pages and other components.

```python
from hazel.dsl import Component, Image, Label

class AlbumArt(Component):
    props = [("cover", "string"), ("title", "string")]

    def body(self):
        Image(self.cover, size=(180, 180), style="album")
        Label(self.title, style="title_overlay")
```

Used in a page (props accept `bind.*` just like widget kwargs):

```python
class NowPlaying(Page):
    state = [("playback", "hazel_playback_t")]
    def body(self):
        AlbumArt(cover=bind.playback.current_track.cover_path,
                 title=bind.playback.current_track.title)
        with Row(style="transport"):
            ...
```

### 7.3 Styles

Styles live in a `.styles.py` module as a named `Stylesheet`. Widgets and
components reference them by name (`style="album"`). Styles support
inheritance via `base=` - beyond what a static data format can express.

```python
# apps/music/music.styles.py
from hazel.dsl import Stylesheet, Style

styles = Stylesheet("music")

styles["album"] = Style(
    width=180, height=180, radius=12, clip=True, bg="transparent",
)

styles["title"] = Style(
    font="montserrat_20", color="text_primary", align="center",
    width="match", pad=4,
)

styles["title_overlay"] = Style(
    base="title",                 # inherit, then override
    color="text_on_image",
    font="montserrat_18",
)

styles["transport"] = Style(
    gap=24, pad=8, align="bottom",
)
```

The generator emits one C table per stylesheet (`hazel_style_music[]`),
looked up by name at create time.

### 7.4 Bindings

`bind` is a path proxy: `bind.playback.current_track.title` records the
field path at import time. The generator emits a `hazel_bind_*` call (the
runtime API in section 4) wired to that field; the C compiler checks
types. Bindings compile to C - no runtime expression evaluator.
Current-stage bindings are single-field only; conditional show/hide uses
`visible=` or `hidden=` on a bool field, as in the play/pause buttons
above.

### 7.5 What the generator emits

```
generated/
  ui/now_playing.h / .c      - widget tree + hazel_bind_* registration
  ui/album_art.h / .c        - component factory, reusable
  ui/music_styles.c          - hazel_style_music[] table
```

Each emitted block carries a `/* src: <file>:<line> */` comment so
generated C maps back to the DSL source. The app developer writes only the
`.page.py` / `.component.py` / `.styles.py` files plus the C `on_click`
callbacks; the generator does the rest, and the runtime (section 4)
handles lifecycle (pause bindings on INACTIVE, flush on ACTIVE).

### 7.6 Future: .hsx authoring + a C/Rust generator

Python is the interim frontend, not the destination. The long-term plan:
a purpose-built **`.hsx`** syntax (JSX-like, language-agnostic) in `.hsx`
files, and the generator reimplemented in **C or Rust** so the DSL tool
no longer depends on Python. Both target the same semantic model (above)
and the same Hazel C runtime.

```hsx
// apps/music/pages/now_playing.hsx
page NowPlaying {
  state playback: hazel_playback_t

  Image src={playback.current_track.cover_path} size=(180, 180) style="album"
  Label text={playback.current_track.title} style="title"
  Row style="transport" {
    Button icon="prev"  on_click="hazel_audio_skip" args=(-1)
    Button icon="pause" on_click="hazel_audio_toggle" visible={playback.playing}
    Button icon="play"  on_click="hazel_audio_toggle" hidden={playback.playing}
    Button icon="next"  on_click="hazel_audio_skip" args=(1)
  }
}
```

Migrating is two localized swaps, not a rewrite: Python -> .hsx is a
frontend change (parse .hsx into the same semantic model), and generator
Python -> C/Rust is a backend change (emit the same C from the same
model). Neither touches the runtime or the screens' semantics. The Python
DSL exists now only to avoid writing a parser while the model is still
moving; once the model is stable, .hsx + a C/Rust generator replaces it.

## 8. Integration with the app lifecycle

The UI framework plugs into the AppDelegate callbacks from
[app-lifecycle.md](./app-lifecycle.md):

| Lifecycle callback | UI framework action |
|---|---|
| `on_create` | App calls `hazel_nav_init(app)` + `hazel_nav_push(app, root_page_create())` |
| `on_will_enter_foreground` | App rebuilds screen from retained state; calls `hazel_nav_restore(app, saved_page_stack)` |
| `on_did_become_active` | Framework resumes all `hazel_binding` observers; restarts animation timers |
| `on_will_resign_active` | Framework pauses all bindings; stops animation timers |
| `on_did_enter_background` | Framework destroys all views; nav stack saved to `user_ctx` (page IDs only, not widgets) |
| `on_terminate` | Framework destroys all views; frees nav state; releases service handles |

## 9. Source tree layout (target)

```
scripts/
  hazel_ui_gen.py                 - Python DSL -> C generator (section 7)

src/
  main.c                          - hazel_init(), then launch first app
  hazel/
    hazel.h                       - public umbrella header
    app_manager.h / .c            - navigation stack, lifecycle driver
    app.h / .c                    - hazel_app_t, delegate dispatch
    ui/
      hazel_view.h / .c           - view base type
      hazel_components.h / .c     - pre-styled watch widgets
      hazel_nav.h / .c            - per-app page stack
      hazel_binding.h / .c        - state->widget binding (lv_observer wrapper)
    services/
      hazel_audio.h / .c          - I2S1 + MAX98357
      hazel_storage.h / .c        - microSD + FatFS
      hazel_display.h / .c        - ST7789 + backlight + tick
      hazel_input.h / .c          - CST816T touch + gesture recognition
      hazel_power.h / .c          - sleep/wake, regulator
      hazel_time.h / .c           - RTC wrapper
  apps/
    watchface/
      watchface_app.c             - default watch face
    music/
      music_app.c                 - delegate implementation
      music.styles.py             - DSL: music stylesheet (section 7.3)
      pages/
        library.page.py           - DSL: Library (root)   -> generated/library_page.c
        album_detail.page.py      - DSL: Album/Playlist detail
        now_playing.page.py       - DSL: Now Playing (player)
        queue.page.py             - DSL: Queue modal
      generated/                  - emitted by hazel_ui_gen (git-ignored)
        *_page.c / *_page.h
        music_styles.c
```

## 10. Phase 1 implementation order

1. **`hazel_view` + `hazel_nav`** - view abstraction and page stack (no binding yet).
2. **`hazel_components`** - the first 3-4 components (label, image, button, list_row).
3. **`hazel_binding`** - `lv_observer` wrapper with lifecycle awareness.
4. **`hazel_ui_gen`** - the Python DSL generator (section 7), emitting C against steps 1-3. Start once the runtime API in 1-3 is firm.
5. **`app_manager` + `app`** - the 5-state lifecycle from app-lifecycle.md.
6. **`hazel_input`** - touch + gesture (swipe-up HOME, vertical swipe, tap).
7. **`hazel_display`** - tick cadence (30 fps active, 1 fps inactive).
8. **Watch face app** - minimal clock, first screen authored in the DSL; proves the full pipeline.
9. **Music app** - pages: Library -> Detail -> Now Playing -> Queue.

## 11. References

- LVGL 9 Observer (reactive binding): https://docs.lvgl.io/master/others/observer.html
- LVGL 9 Display API: https://docs.lvgl.io/master/porting/display.html
- LVGL 9 Input devices: https://docs.lvgl.io/master/porting/indev.html
- SwiftUI View protocol: https://developer.apple.com/documentation/swiftui/view
- watchOS app life cycle: https://developer.apple.com/documentation/watchkit/working-with-the-watchos-app-life-cycle
- Zephyr devicetree: https://docs.zephyrproject.org/latest/build/dts/
