param(
    [string]$ZephyrBase = $env:ZEPHYR_BASE
)

$ErrorActionPreference = "Stop"

if (-not $ZephyrBase) {
    throw "ZEPHYR_BASE is not set. Run scripts/env.ps1 first or pass -ZephyrBase."
}

$patchFiles = Get-ChildItem (Join-Path $PSScriptRoot "..\patches\zephyr\*.patch") |
    Sort-Object Name

function Test-GitApply {
    param(
        [Parameter(Mandatory=$true)][string]$PatchFile,
        [switch]$Reverse
    )

    $savedPreference = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        if ($Reverse) {
            git -C $ZephyrBase apply --reverse --check $PatchFile 2>$null
        } else {
            git -C $ZephyrBase apply --check $PatchFile 2>$null
        }
        return $LASTEXITCODE -eq 0
    }
    finally {
        $ErrorActionPreference = $savedPreference
    }
}

foreach ($patch in $patchFiles) {
    $patchFile = $patch.FullName
    if (Test-GitApply -PatchFile $patchFile) {
        git -C $ZephyrBase apply $patchFile
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to apply Zephyr patch $($patch.Name)."
        }
        Write-Host "Applied $($patch.Name) to $ZephyrBase" -ForegroundColor Green
        continue
    }

    if (Test-GitApply -PatchFile $patchFile -Reverse) {
        Write-Host "$($patch.Name) is already applied." -ForegroundColor Yellow
        continue
    }

    throw "The Zephyr source does not match $($patch.Name); patch was not applied."
}
