# Pristine build for a supported board.
# Usage:  .\scripts\build.ps1 [-Board sf32lb52_devkit_nano]

param(
    [string]$Board = "esp32s3_devkitc/esp32s3/procpu"
)

. (Join-Path $PSScriptRoot 'env.ps1')

Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    west build -b $Board --pristine
} finally {
    Pop-Location
}
