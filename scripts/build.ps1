# Pristine build for esp32s3_devkitc/esp32s3/procpu.
# Usage:  .\scripts\build.ps1

. (Join-Path $PSScriptRoot 'env.ps1')

Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    west build -b esp32s3_devkitc/esp32s3/procpu --pristine
} finally {
    Pop-Location
}
