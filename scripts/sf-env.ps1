$ErrorActionPreference = 'Stop'

$env:PROCESSOR_ARCHITECTURE = 'AMD64'
$env:SIFLI_SDK_TOOLS_PATH = 'D:\env\sifli-tools'

$sfSdkRoot = 'D:\env\SiFli-SDK'
if (-not (Test-Path -LiteralPath "$sfSdkRoot\export.ps1")) {
    throw "SiFli SDK not found at $sfSdkRoot"
}

Push-Location $sfSdkRoot
try {
    . .\export.ps1
}
finally {
    Pop-Location
}

# The activation script can leave both `Path` and `PATH` entries in a Windows
# process. Native Python then sees the stale one and cannot locate GCC. Collapse
# them into one canonical process variable.
$sfActivatedPath = $env:PATH
[Environment]::SetEnvironmentVariable('Path', $null, 'Process')
[Environment]::SetEnvironmentVariable('PATH', $null, 'Process')
[Environment]::SetEnvironmentVariable('PATH', $sfActivatedPath, 'Process')

# SDK v2.4's export.ps1 assigns the complete PATH string to RTT_EXEC_PATH.
# SCons expects this variable to contain only the compiler bin directory.
$env:RTT_EXEC_PATH = 'D:\env\sifli-tools\tools\arm-none-eabi-gcc\14.2.1\bin'
