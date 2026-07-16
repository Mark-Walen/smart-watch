# Agent guide

Quick reference for AI assistants and new contributors. Avoids re-hitting
the issues already solved during initial bring-up.

## Environment (Windows / PowerShell)

Hard-coded paths used by this project:

- venv: `d:\env\zephyrproject\.venv`
- Zephyr base: `D:\env\zephyrproject\zephyr` (v4.4.99)
- Zephyr SDK: `D:\env\zephyr-sdk` (1.0.1, toolchain `xtensa-espressif_esp32s3_zephyr-elf`)
- 7-Zip on PATH: `C:\Program Files\7-Zip` (required by SDK setup)
- Python: 3.13.x (3.11 is too old)

Activate every shell session:

```powershell
. .\scripts\env.ps1
```

## Build / flash / monitor

Use the unified script — do not re-invent commands:

```powershell
.\scripts\east.ps1 build
.\scripts\east.ps1 flash    -Port COM4
.\scripts\east.ps1 monitor  -Port COM4
.\scripts\east.ps1 all      -Port COM4   # build + flash + monitor
```

Notes:

- Default flash port is `COM4`.
- Always pass `--no-rebuild` to `west flash` on Windows; ninja's globbing
  sometimes errors with `GetOverlappedResult` during the implicit rebuild.
- `west packages pip --install` was already run once to install
  `esptool>=5.0.2` and friends. Re-run only if dependencies change.

## Hardware (ESP32-S3-WROOM-1 N16R8)

- 16 MB flash, 8 MB **Octal** PSRAM (not Quad — that's the common pitfall).
- Display: ST7789P3 240x284 over SPI2 / MIPI-DBI 4-wire.
- Touch: CST816T over I2C1, addr `0x15`.
- Mic INMP441 on I2S0; Speaker MAX98357 on I2S1.
- microSD on SPI3 (SD-SPI slot).
- **GPIO6 conflict**: shared between MAX98357 SD and INMP441 SD.
  Enable only one at a time.
- LCD backlight is GPIO46 driven by a `regulator-fixed` node — needs
  `CONFIG_REGULATOR=y` or it stays off.

## Settings that matter (do not regress)

In `prj.conf`:

```
CONFIG_REGULATOR=y                  # backlight regulator-fixed
CONFIG_DMA=y                        # required by I2S driver
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
CONFIG_ESPTOOLPY_FLASHFREQ_80M=y
CONFIG_ESP_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y            # NOT QUAD
CONFIG_SPIRAM_TYPE_ESPPSRAM64=y
CONFIG_SPIRAM_SPEED_80M=y
CONFIG_LV_COLOR_DEPTH_16=y
CONFIG_LV_COLOR_16_SWAP=y           # ST7789 expects byte-swapped RGB565
```

In `boards/esp32s3_devkitc_procpu.overlay`:

- `&dma { status = "okay"; };`
- `&psram0 { size = <0x800000>; };`
- ST7789 init params come from the **vendor** sequence (not the Zephyr
  sample defaults). Key values: `mdac = 0x00`, `vcom = 0x21`,
  `gctrl = 0x05`, `vrhs = 0x15`, vendor-supplied `pvgam`/`nvgam`.
  Driver sends `0x21` (inversion ON) by default — keep it that way unless
  you also flip the LV color polarity.
- `mipi-max-frequency = 20 MHz` is the verified-stable value.

## Already-applied fixes (do not redo)

1. Renamed SD-on-SPI label `sdhc0` → `sd0` (collision with built-in node).
2. Removed `CONFIG_SD_STACK=y` (auto-selected, not user-configurable).
3. Removed `CONFIG_LV_USE_BTN=y` (renamed in current LVGL).
4. Renamed `CONFIG_INPUT_HYNITRON_CST8XX` → `CONFIG_INPUT_CST8XX`.
5. Recreated venv with Python 3.13 (3.11 was too old).

## Current app

`src/main.c` currently launches `lv_demo_widgets()` (the `lv_demo_music()`
mention was stale). The Zephyr LVGL module does not build the demos by
default, so demo sources + image assets are listed explicitly in
`CMakeLists.txt`. Use the small (272-px) asset variants — `*_large.c` files
are excluded.

## Hazel Watch framework (in design)

The project is moving from LVGL demos to a watchOS-style app framework
called **Hazel**, with a Music app as the first product. Design docs live in
`docs/hazel-watch/` — read them before touching app/lifecycle code:

- `docs/hazel-watch/app-lifecycle.md` — 5-state app lifecycle (NOT_RUNNING,
  INACTIVE, ACTIVE, BACKGROUND, SUSPENDED), delegate callbacks, AppManager,
  services, LVGL mapping.
- `docs/hazel-watch/music-app-design.md` — Music app screens, data model,
  navigation, lifecycle mapping.
- `docs/hazel-watch/ui-framework.md` — SwiftUI-inspired UI framework design:
  why we chose a thin C runtime over a Python DSL for Phase 1, how
  `lv_subject_t` / `lv_observer` / `lv_*_bind_*()` (LVGL 9.6) feed into
  Hazel's `hazel_view` + `hazel_binding` + `hazel_components` + `hazel_nav`.

Locked product decisions (do not re-debate):

1. **HOME input.** A physical HOME button **will** ship on final hardware.
   Until then, use a **bottom-edge swipe-up gesture** (iPhone-style) as
   HOME. `hazel_input` treats both identically — swapping later is a
   driver-only change.
2. **Audio format.** Phase 1 is **WAV only** (16-bit PCM, 44.1 kHz, stereo
   downmixed to mono for MAX98357). No MP3/FLAC decoder on ESP32-S3; a
   better watch SoC may be explored later. Keep `hazel_audio` format-agnostic.
3. **AOD / INACTIVE render.** Frontmost app renders a **dimmed snapshot**
   while INACTIVE (AOD surrogate) — do not blank. Snapshot: static art +
   title/artist + slow (≤ 0.25 Hz) progress tick; no anims, no input.
4. **Suspend-while-playing.** The Music app is **pinned resident** while
   `hazel_audio` is actively playing (BACKGROUND ok, SUSPENDED never). It
   becomes SUSPEND-eligible only after a real stop (pause is not enough).

## Diagnostics shortcuts

- "Display device not ready" → check ST7789 init params, MIPI-DBI wiring.
- Black/blank screen but no errors → backlight off (check `CONFIG_REGULATOR`).
- Greenish background / wrong colors → `CONFIG_LV_COLOR_16_SWAP` missing.
- "PSRAM chip is not connected" / wrong line mode → flip QUAD↔OCT.
- "DMA peripheral is not enabled" at compile time → `&dma` status not okay.
- ROM "SHA-256 comparison failed" line is benign with the Zephyr
  Simple-boot path; not an error.

## Don'ts

- Don't add features beyond what's asked. The project is small; resist
  adding abstractions or backwards-compat shims.
- Don't run `git push --force` or destructive git ops without an explicit
  request.
- Don't `west flash` while `miniterm` holds the COM port — it will fail
  with "port is busy". Quit miniterm with `Ctrl+]` first.
