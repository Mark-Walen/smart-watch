# Open a serial monitor on the given COM port (default COM4) at 115200 baud.
# Usage:  .\scripts\monitor.ps1 [-Port COM4]

param(
    [string]$Port = "COM4"
)

. (Join-Path $PSScriptRoot 'env.ps1')

python -m serial.tools.miniterm $Port 115200
