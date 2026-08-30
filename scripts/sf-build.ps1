param(
    [string]$Board = 'sf32lb52-nano_52j',
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\sf-env.ps1"

$projectDir = Join-Path $repoRoot 'sf_debug\i2c3_probe\project'
Push-Location $projectDir
try {
    if ($Clean) {
        scons --board=$Board -c
    }
    scons --board=$Board -j8
    if ($LASTEXITCODE -ne 0) {
        throw "SiFli build failed with exit code $LASTEXITCODE"
    }
}
finally {
    Pop-Location
}
