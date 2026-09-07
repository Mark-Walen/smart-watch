param(
    [string]$Port = 'COM7',
    [string]$Board = 'sf32lb52-nano_52j'
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\sf-env.ps1"

$buildDir = Join-Path $repoRoot "sf_debug\amoled_co5300\project\build_${Board}_hcpu"
$bootloader = Join-Path $buildDir 'bootloader\bootloader.bin'
$main = Join-Path $buildDir 'main.bin'
$ftab = Join-Path $buildDir 'ftab\ftab.bin'

foreach ($image in @($bootloader, $main, $ftab)) {
    if (-not (Test-Path -LiteralPath $image)) {
        throw "Missing image: $image. Run .\scripts\sf-amoled-build.ps1 first."
    }
}

& sftool -p $Port -c SF32LB52 -m nor write_flash `
    "$bootloader@0x12010000" `
    "$main@0x12020000" `
    "$ftab@0x12000000"
if ($LASTEXITCODE -ne 0) {
    throw "SiFli AMOLED flash failed with exit code $LASTEXITCODE"
}
