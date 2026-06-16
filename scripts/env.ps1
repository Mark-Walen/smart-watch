# Activate Zephyr build environment for this project.
# Usage:  . .\scripts\env.ps1     (note the leading dot to dot-source)

. d:\env\zephyrproject\.venv\Scripts\Activate.ps1
$env:PATH = "C:\Program Files\7-Zip;$env:PATH"
$env:ZEPHYR_BASE = "D:\env\zephyrproject\zephyr"
$env:ZEPHYR_SDK_INSTALL_DIR = "D:\env\zephyr-sdk"

Write-Host "Zephyr env ready: ZEPHYR_BASE=$env:ZEPHYR_BASE" -ForegroundColor Green
