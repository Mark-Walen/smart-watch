# Unified entry: build / flash / monitor / all.
# Usage:
#   .\scripts\east.ps1 build [-Board sf32lb52_devkit_nano]
#   .\scripts\east.ps1 flash [-Board sf32lb52_devkit_nano] [-Port COM4]
#   .\scripts\east.ps1 monitor [-Port COM4] [-Baud 1000000]
#   .\scripts\east.ps1 all [-Board sf32lb52_devkit_nano] [-Port COM4]

param(
    [Parameter(Mandatory=$true, Position=0)]
    [ValidateSet('build', 'flash', 'monitor', 'all')]
    [string]$Command,

    [string]$Port = "COM4",
    [string]$Board = "esp32s3_devkitc/esp32s3/procpu",
    [int]$Baud = 0
)

. (Join-Path $PSScriptRoot 'env.ps1')

$projectRoot = Split-Path -Parent $PSScriptRoot
$monitorBaud = if ($Baud -gt 0) {
    $Baud
} elseif ($Board -eq 'sf32lb52_devkit_nano') {
    1000000
} else {
    115200
}

function Invoke-BoardFlash {
    if ($Board -like 'esp32s3_devkitc*') {
        west flash --no-rebuild --esp-device $Port
    } else {
        west flash --no-rebuild --port $Port
    }
}

Push-Location $projectRoot
try {
    switch ($Command) {
        'build' {
            west build -b $Board --pristine
        }
        'flash' {
            Invoke-BoardFlash
        }
        'monitor' {
            python -m serial.tools.miniterm $Port $monitorBaud
        }
        'all' {
            west build -b $Board --pristine
            if ($LASTEXITCODE -ne 0) { throw "build failed" }
            Invoke-BoardFlash
            if ($LASTEXITCODE -ne 0) { throw "flash failed" }
            python -m serial.tools.miniterm $Port $monitorBaud
        }
    }
} finally {
    Pop-Location
}
