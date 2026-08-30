# SF32LB52J HAL-only I2C3 probe

This firmware uses the SiFli SDK directly. It contains neither Zephyr nor sensor
drivers, so it can isolate pin mux, controller, bus, and device-ID problems.

Build from the repository root:

```powershell
.\scripts\sf-build.ps1
```

The default SDK board is `sf32lb52-nano_52j`. The diagnostic UART is 1,000,000
baud. I2C3 runs at 100 kHz on PA44 (SCL) and PA43 (SDA).

Expected device reads:

| Device | 7-bit address | Register | Expected |
|---|---:|---:|---:|
| LSM6DS3TR-C | `0x6A` | `0x0F` | `0x6A` |
| MMC5603NJ | `0x30` | `0x39` | `0x10` |
| LTR-303ALS-01 | `0x29` | `0x86` | `0xA0` |

Close miniterm before flashing so it does not hold COM7 open, then run:

```powershell
.\scripts\sf-flash.ps1 -Port COM7
```

Reconnect the monitor after flashing:

```powershell
python -m serial.tools.miniterm COM7 1000000
```
