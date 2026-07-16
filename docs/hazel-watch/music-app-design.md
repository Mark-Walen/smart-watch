# Hazel Watch — Music App Design

First app built on the Hazel app lifecycle (see [app-lifecycle.md](./app-lifecycle.md)).
Goal: an **Apple-Music-on-Apple-Watch** style experience on ESP32-S3 + LVGL.

## 1. Scope & non-goals

**In scope (Phase 1):**
- Browse a local library stored on the microSD card.
- Play audio through the on-board MAX98357 speaker (I2S1).
- Apple-Watch-Music-like screens: Library, Album/Playlist detail, Now Playing, Queue.
- Playback continues when the user leaves the app (background audio via `hazel_audio`).
- A "Now Playing" mini-control on the watch face when audio is active.

**Out of scope (Phase 1):**
- Streaming from Apple Music / network (no Wi-Fi/BLE-to-phone link yet).
- Siri / voice requests (mic shares GPIO6 with the speaker).
- Offline DRM, synced lyrics, AirPlay output selection.
- Editing playlists on-device.

The content is **local files on SD**, but the UI/UX mirrors Apple Watch Music
so the same app can later be pointed at a streamed source with no UI rework.

## 2. Content source & data model

Music lives on the microSD (SPI3, SD-SPI slot) under `/MUSIC/`. The library
index is built once at first launch and cached to `/MUSIC/.hazel/index.bin`.

```c
typedef struct {
    char     title[64];
    char     artist[64];
    uint32_t duration_ms;
    uint32_t file_offset;   /* byte offset in the source file */
    char     path[96];      /* e.g. "/MUSIC/Album/01.flac" */
} hazel_track_t;

typedef struct {
    char           title[64];
    char           artist[64];
    char           cover_path[96];   /* "/MUSIC/Album/cover.bin" (LVGL bin image) */
    hazel_track_t *tracks;
    uint16_t       track_count;
} hazel_album_t;

/* Playback state — lives in hazel_audio service, survives app background */
typedef struct {
    hazel_track_t *queue;       /* current queue (array) */
    uint16_t       queue_len;
    uint16_t       queue_pos;   /* index now playing */
    bool           playing;
    bool           shuffle;
    uint8_t        repeat;      /* 0 off, 1 all, 2 one */
    uint32_t       position_ms;
    uint32_t       volume;      /* 0..100 */
} hazel_playback_t;
```

Cover art is pre-converted to LVGL binary image format at build time (small
variant, max 200×200, RGB565 byte-swapped to match `CONFIG_LV_COLOR_16_SWAP`).

## 3. Screens

Display is 240×284 (ST7789P3). All screens are full-bleed; the status bar
(time) is drawn by the system, not the app.

### 3.1 Library (root page)
```
┌──────────────────────┐
│  9:41          ⦿     │  ← system status bar
├──────────────────────┤
│ Library              │
│ ┌────┐ Recently Play │
│ │cover│  Mixed tape  │
│ └────┘               │
│ ┌────┐ Albums        │
│ │cover│  After Hours │
│ └────┘  ...          │
│ ┌────┐ Playlists     │
│ │cover│  Workout     │
│ └────┘               │
│ ┌────┐ Songs         │
│ │cover│  All tracks  │
│ └────┘               │
└──────────────────────┘
```
- Vertical scroll list (LVGL `lv_list` or custom tile grid).
- Sections: **Recently Played**, **Albums**, **Playlists**, **Songs**,
  **Downloaded** (Phase 1: everything is local, so Downloaded == Library).
- Tap a row → push Album/Playlist **detail** page.
- "Recently Played" rows tap straight into **Now Playing** with that track's
  album as the queue.

### 3.2 Album / Playlist detail
```
┌──────────────────────┐
│ ‹  After Hours       │  ← back chevron + title
├──────────────────────┤
│      ┌────────┐      │
│      │ cover  │      │  ← 160×160 art
│      └────────┘      │
│   The Weeknd         │
│   14 songs · 56 min  │
│                      │
│   ▶  Play            │
│   ‮  Shuffle         │
│ ──────────────────── │
│ 1  Intro             │
│ 2  Alone Again       │
│ 3  Too Late          │
│ ...                  │
└──────────────────────┘
```
- Tap track → push **Now Playing**, queue = this album starting at that track.
- "Play" / "Shuffle" replace the queue and push Now Playing.

### 3.3 Now Playing (the player)
```
┌──────────────────────┐
│ ‹              ⏷     │  ← back; queue button
├──────────────────────┤
│      ┌────────┐      │
│      │  art   │      │  ← 180×180, animates on play
│      └────────┘      │
│   Save Your Tears    │
│   The Weeknd         │
│                      │
│ ▮▮▮▮▮▮▮▮▯▯▯▯▯▯ 1:23  │  ← progress (tap to scrub)
│                      │
│    ⏮    ⏯    ⏭      │  ← prev / play-pause / next
│                      │
│  ↔ shuffle  ↻ repeat │
└──────────────────────┘
```
- **Album art** scales/pulses subtly while `playing == true`; static when paused.
- **Play/Pause** toggles `hazel_audio_play()` / `hazel_audio_pause()`.
- **Prev/Next** = `hazel_audio_skip(-1/+1)`. Prev within first 3 s goes back a
  track (Apple behavior); later in the track it restarts the track.
- **Progress bar** reflects `position_ms / duration_ms`; tapping seeks.
- **Volume**: vertical swipe anywhere on art → `hazel_audio_set_volume()`
  (replaces the Digital Crown).
- **Queue button** (⏷) → present **Queue** modal.
- **Shuffle/Repeat** toggle `hazel_playback_t` flags; reflected in audio service.
- Tapping the art hides the controls (Apple-style "clean" view); tap again restores.

### 3.4 Queue (modal — "Playing Next")
```
┌──────────────────────┐
│ Playing Next     ✕   │
├──────────────────────┤
│ ▶ Save Your Tears    │  ← now playing (highlighted)
│   Alone Again        │
│   Too Late           │
│   ...                │
└──────────────────────┘
```
- Swipe-left on a row → Play Next / Play Last (queue reorder).
- Dismiss (✕ or swipe down) returns to Now Playing.

## 4. Navigation flow

```
                push            push (tap track)
   Library ──────────► Detail ──────────────► Now Playing
     ▲                   │                       │
     │                   │ push (Play/Shuffle)   │ present
     │                   └──────────► Now Playing│
     │                                           ▼
     │ pop-to-root (HOME)                    Queue (modal)
     └─────────────────────────────────────────────┘
```
- **Back** from Now Playing → Detail (does NOT stop audio).
- **HOME** from anywhere → watch face; app goes BACKGROUND; **audio keeps playing**.
- Watch face shows a **Now Playing complication** while `hazel_audio` is active;
  tapping it re-opens the app straight to Now Playing (B' + nav restore).

## 5. Lifecycle mapping

This is the core of the design: what each Hazel callback does in the Music app.

| Callback | Music app action |
|---|---|
| `on_create` | Open SD via `hazel_storage`; load/build library index into `user_ctx`; register `hazel_audio` listener; build **Library** root page. |
| `on_will_enter_foreground` | Rebuild current page (Library/Detail/Now Playing) from `user_ctx`; if audio active, restore Now Playing as top page so the user lands on the player. |
| `on_did_become_active` | Start art animation if on Now Playing & `playing`; resume progress-bar timer (1 Hz LVGL timer); enable gesture input. |
| `on_will_resign_active` | Pause art animation; stop progress timer (battery); keep audio running. |
| `on_did_enter_background` | Save `queue_pos`, `position_ms`, `shuffle`/`repeat` to `/MUSIC/.hazel/state.bin` for crash resume; **keep** `hazel_audio` handle (audio continues); drop the LVGL screen (`root = NULL`). |
| `on_terminate` | If this app owns the active queue, optionally keep audio (decision: keep playing — Apple does) **or** stop on user-initiated quit; release `hazel_audio` listener; free `user_ctx`. (See §8.) |

Key invariant: **audio is owned by `hazel_audio`, not the Music app.** The app
going BACKGROUND never interrupts playback; it only stops owning a screen.
This is exactly how Apple Watch background audio works.

## 6. Interaction model

| Gesture | Action |
|---|---|
| Tap row | open / play |
| Vertical swipe (list) | scroll |
| Vertical swipe (Now Playing art) | volume ± |
| Horizontal swipe (Now Playing) | next / prev track |
| Tap art (Now Playing) | toggle controls hide/show |
| Long-press track | Play Next / Play Last (queue) |
| Back / HOME | pop / return to watch face (audio continues) |

No on-screen keyboard in Phase 1; Search is deferred (would need an input method).

## 7. Hardware constraints & mitigations

- **GPIO6 conflict (MAX98357 SD ↔ INMP441 SD):** while the Music app is alive
  and audio is armed, the mic service must stay disabled. `hazel_audio`
  enforces mutual exclusion; the Music app treats mic as unavailable.
- **MAX98357 on I2S1, DMA required:** already covered by `CONFIG_DMA=y` and
  `&dma { status = "okay"; }` in the overlay. Audio service configures I2S1
  once at first `hazel_audio_play()`.
- **microSD on SPI3:** library reads are bursty (load track, read cover).
  Keep decoded audio buffers in PSRAM; stream from SD in 4–8 KB chunks via
  a dedicated workqueue so the LVGL tick never blocks.
- **8 MB octal PSRAM:** cover-art decode buffers + `user_ctx` live here.
  Confirm `CONFIG_SPIRAM_MODE_OCT=y` (NOT QUAD) per agent.md.
- **No Digital Crown:** volume = vertical swipe; scrubbing = tap-drag on bar.
- **Backlight regulator (GPIO46):** app does not touch it; `hazel_power` dims
  on INACTIVE timeout and blanks on BACKGROUND.

## 8. Background audio & the "quit" question

Apple Watch keeps audio playing when you leave the Music app and only stops
on explicit pause/skip. Hazel matches this:

- **HOME / open another app** → Music → BACKGROUND, audio continues, watch
  face shows Now Playing complication.
- **User pauses from the complication** → audio pauses, app stays BACKGROUND.
- **Memory pressure** while BACKGROUND → Music stays resident (pinned while
  audio is playing, decision §11.4); it is **not** SUSPENDED. The LVGL
  screen stays destroyed; only `user_ctx` + the `hazel_audio` handle live on.
  Re-open = `on_will_enter_foreground` rebuilds UI from the service's live
  `hazel_playback_t` — the Now Playing page is restored.
- **Explicit stop** (long-press pause / "Stop" in complication) → audio
  service stops; the app is now eligible for SUSPEND on the next memory
  pressure event.

This means the **source of truth for playback is always `hazel_audio`**, and
the Music app is just one of possibly several UIs (app + complication) onto it.

## 9. Assets (CMakeLists)

Following the existing pattern in `CMakeLists.txt` (small variants only,
`*_large.c` excluded), the Music app ships:
- Default cover placeholder (LVGL bin image, RGB565 swapped).
- Icons: play, pause, prev, next, shuffle, repeat, queue, back chevron.
- Per-album covers are **runtime** files on SD (`cover_path`), not compiled in.

## 10. Build integration (planned)

Replace the current `lv_demo_widgets()` launch in `src/main.c` with a Hazel
bootstrap: init services, push the watch face, then open the Music app on
first-run (or last-used app). Concretely:

```
main() → hazel_init() → hazel_open(&music_app)
```

`music_app` is a `hazel_app_t` with the delegate from §5. Source layout
(target, not yet created):
```
src/
  hazel/        app_manager.c, app.c, services/*
  apps/
    music/      music_app.c, pages/{library,detail,now_playing,queue}.c
```

## 11. Open questions

1. Physical HOME button: confirm whether the board exposes one or we use a
   gesture (long-press top edge). Affects `hazel_input`.
2. Audio format: WAV (trivial) vs MP3/FLAC (needs decoder + CPU budget).
   Phase 1 recommendation: 16-bit PCM WAV @ 44.1 kHz stereo downmixed to mono
   for the MAX98357; add a decoder later.
3. AOD/Always-On: do we render a dimmed Now Playing snapshot on INACTIVE, or
   just blank? Phase 1 = blank for battery; revisit in Phase 2.
4. Should SUSPENDING the Music app while audio is active be allowed at all,
   or do we pin it resident (never SUSPENDED) until audio stops? Recommendation:
   pin resident while `hazel_audio` is playing.

## 12. Reference

- Apple, *Play music on Apple Watch* —
  https://support.apple.com/guide/watch/apd70768b20b/watchos
- Apple, *Use Now Playing on Apple Watch* —
  https://support.apple.com/guide/watch/apd4ea5db227/watchos
- Apple, *Adding a Now Playing View* —
  https://developer.apple.com/documentation/WatchKit/adding-a-now-playing-view
