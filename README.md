# Smart Watch (Zephyr / ESP32-S3 DevKitC)

Hardware:
- LCD: ST7789P3 (240x284, 1.83") on SPI2 via MIPI-DBI
- Touch: CST816T on I2C1
- Mic: INMP441 on I2S0 (RX)
- Speaker: MAX98357 on I2S1 (TX)
- microSD: SPI3
- Module: ESP32-S3-WROOM-1 N16R8 (16 MB flash + 8 MB Octal PSRAM)

## Pin map

| Function          | GPIO          |
|-------------------|---------------|
| LCD MOSI          | 10            |
| LCD SCLK          | 12            |
| LCD CS            | 11            |
| LCD DC            | 14            |
| LCD RESET         | 13            |
| LCD Backlight     | 46            |
| Touch SDA         | 9             |
| Touch SCL         | 8             |
| Touch INT         | 18            |
| Touch RST         | 17            |
| MAX98357 LRC      | 16            |
| MAX98357 BCLK     | 15            |
| MAX98357 DIN      | 7             |
| MAX98357 SD       | 6 (shared!)   |
| MAX98357 GAIN     | 41            |
| INMP441 WS        | 4             |
| INMP441 SCLK      | 5             |
| INMP441 SD        | 6 (shared!)   |
| TF CS             | 39            |
| TF MOSI           | 35            |
| TF CLK            | 36            |
| TF MISO           | 37            |

Warning: GPIO6 is shared between MAX98357 SD (shutdown control) and INMP441
data line. Driving SD high to enable the speaker may interfere with the mic
data line. Treat the GPIO as MAX98357 enable only when the mic is not in use.

## Environment

Set up once per shell session (or use the helper scripts below):

```powershell
. d:\env\zephyrproject\.venv\Scripts\Activate.ps1
$env:PATH = "C:\Program Files\7-Zip;$env:PATH"
$env:ZEPHYR_BASE = "D:\env\zephyrproject\zephyr"
$env:ZEPHYR_SDK_INSTALL_DIR = "D:\env\zephyr-sdk"
```

## Build / flash / monitor

Unified entry script (recommended):

```powershell
. .\scripts\env.ps1                       # once per shell
.\scripts\east.ps1 build                  # pristine build
.\scripts\east.ps1 flash                  # default COM4
.\scripts\east.ps1 flash   -Port COM5
.\scripts\east.ps1 monitor                # serial monitor 115200
.\scripts\east.ps1 all     -Port COM4     # build + flash + monitor
```

Individual helper scripts are also available:
[`build.ps1`](scripts/build.ps1),
[`flash.ps1`](scripts/flash.ps1),
[`monitor.ps1`](scripts/monitor.ps1).

Equivalent raw commands:

```powershell
cd d:\git\smart_watch
west build -b esp32s3_devkitc/esp32s3/procpu --pristine
west flash --no-rebuild --esp-device COM4
python -m serial.tools.miniterm COM4 115200
```

## Current app

`src/main.c` launches the LVGL **music player demo** (`lv_demo_music`) to
exercise the display + LVGL stack. Replace it with your own UI when ready.
