# Flash the existing build to the board over UART.
# Usage:  .\scripts\flash.ps1 [-Port COM4]

param(
    [string]$Port = "COM4"
)

. (Join-Path $PSScriptRoot 'env.ps1')

Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    west flash --no-rebuild --esp-device $Port
} finally {
    Pop-Location
}
