# Flash the existing build to the board over UART.
# Usage:  .\scripts\flash.ps1 [-Board sf32lb52_devkit_nano] [-Port COM4]

param(
    [string]$Board = "esp32s3_devkitc/esp32s3/procpu",
    [string]$Port = "COM4"
)

. (Join-Path $PSScriptRoot 'env.ps1')

Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    if ($Board -like 'esp32s3_devkitc*') {
        west flash --no-rebuild --esp-device $Port
    } else {
        west flash --no-rebuild --port $Port
    }
} finally {
    Pop-Location
}
