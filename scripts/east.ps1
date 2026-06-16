# Unified entry: build / flash / monitor / all.
# Usage:
#   .\scripts\east.ps1 build
#   .\scripts\east.ps1 flash         [-Port COM4]
#   .\scripts\east.ps1 monitor       [-Port COM4]
#   .\scripts\east.ps1 all           [-Port COM4]   # build + flash + monitor

param(
    [Parameter(Mandatory=$true, Position=0)]
    [ValidateSet('build', 'flash', 'monitor', 'all')]
    [string]$Command,

    [string]$Port = "COM4"
)

. (Join-Path $PSScriptRoot 'env.ps1')

$projectRoot = Split-Path -Parent $PSScriptRoot
Push-Location $projectRoot
try {
    switch ($Command) {
        'build' {
            west build -b esp32s3_devkitc/esp32s3/procpu --pristine
        }
        'flash' {
            west flash --no-rebuild --esp-device $Port
        }
        'monitor' {
            python -m serial.tools.miniterm $Port 115200
        }
        'all' {
            west build -b esp32s3_devkitc/esp32s3/procpu --pristine
            if ($LASTEXITCODE -ne 0) { throw "build failed" }
            west flash --no-rebuild --esp-device $Port
            if ($LASTEXITCODE -ne 0) { throw "flash failed" }
            python -m serial.tools.miniterm $Port 115200
        }
    }
} finally {
    Pop-Location
}
