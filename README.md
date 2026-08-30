# Smart Watch (Zephyr / ESP32-S3 and SF32LB52J)

ESP32-S3 hardware:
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

## SF32LB52J prototype

The `sf32lb52_devkit_nano` target supports the SF32LB52JUD6 prototype shown in
`SCH_SF32LB52-DevKit-Nano_2026-08-21.pdf`.

| Function | Device / signal |
|---|---|
| SoC | SF32LB52JUD6 |
| Debug UART | USART1: PA19 TX, PA18 RX, 1 Mbaud |
| Sensor bus | I2C3: PA43 SDA, PA44 SCL, 100 kHz during bring-up |
| IMU | LSM6DS3TR-C, 7-bit address 0x6A (SA0 grounded), INT1 on PA36 |
| Magnetometer | MMC5603NJ, address 0x30 |
| Ambient light | LTR-303ALS-01, address 0x29 |
| Vibration motor | PA41 / GPTIM2 channel 1 PWM |
| Display | AM213Q410502LK, 2.13-inch 410x502 AMOLED, not fitted on current prototype |
| Display bus | PA03 CS, PA04 CLK, PA05-PA08 D0-D3, PA00 RST, PA02 TE |
| Touch | CST820, part of AMOLED module; not fitted on current prototype |
| Touch control | PA09 active-low INT, PA10 active-low RST |
| MicroSD | SPI2: PA37 MOSI, PA38 MISO, PA39 SCK, PA40 CS |
| Card detect | PA42, active-low with internal pull-up |
| KEY1 | PA34, active-high; hold for 10 seconds to cold-reset |
| KEY2 | PA33, active-high |
| LED1 | PA31, active-low |
| LED2 | PA32, active-low |

The LTR-303ALS-01 uses Zephyr's register-compatible LTR-329 driver. The AMOLED
uses a board-local Zephyr display driver with the panel vendor's exact CO5300
QSPI initialization and its 22-pixel horizontal RAM offset. CST820 uses
Zephyr's `hynitron,cst8xx` input driver (CST820 chip ID `0xB7`). The MicroSD
slot uses Zephyr's SPI SDHC/SDMMC stack at up to 12 MHz and automatically mounts
an existing FAT volume at `/SD:`. Automatic formatting is intentionally
disabled.

The current prototype build leaves the AMOLED/CST820 nodes disabled because the
module is not fitted. I2C3 initially runs at 100 kHz and uses the fitted
LSM6DS3TR-C, MMC5603NJ, and LTR-303ALS-01 through Zephyr's sensor API. The
SD-card stack remains disabled in this diagnostic image.

The raw I2C3 stage passed with the expected identities (`0x6A`, `0x10`, and
`0xA0`). The current stage enables the Zephyr LSM6DSL, MMC56X3, and LTR329
sensor drivers and reports live accelerometer, gyroscope, magnetometer, and
ambient-light samples. The display and unrelated peripherals remain disabled
for this prototype image.

The upstream SF32LB Zephyr I2C driver does not program the 48 MHz clock divider,
uses the controller's bus-reset engine for 100 kHz traffic, and accesses its
32-bit data register as bytes. The repository patch aligns these details with
the working SiFli HAL and returns transfer failures to callers. Apply it once
before building:

```powershell
.\scripts\env.ps1
.\scripts\patch-zephyr.ps1
```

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
.\scripts\east.ps1 build                  # ESP32-S3 pristine build
.\scripts\east.ps1 build -Board sf32lb52_devkit_nano
.\scripts\east.ps1 flash                  # default COM4
.\scripts\east.ps1 flash -Board sf32lb52_devkit_nano -Port COM5
.\scripts\east.ps1 flash   -Port COM5
.\scripts\east.ps1 monitor                # serial monitor 115200
.\scripts\east.ps1 monitor -Board sf32lb52_devkit_nano -Port COM5 # 1 Mbaud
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

# SF32LB52J
west build -b sf32lb52_devkit_nano --pristine
west flash --no-rebuild --port COM5
python -m serial.tools.miniterm COM5 1000000
```

## Current app

On the ESP32-S3 target, `src/main.c` launches the Hazel/LVGL demo. On the
SF32LB52J target it runs a hardware bring-up path that initializes the
AM213Q410502LK/CST820 and reports display, touch, MicroSD, IMU, magnetometer,
ambient-light, vibrator-PWM, buttons, and LED readiness over USART1. The
vibration motor and both LEDs are kept off at startup. KEY1 starts a reset
timer when pressed; releasing it cancels the timer, while holding it for 10
seconds performs a cold reboot.
