# Open a serial monitor on the given COM port.
# Usage:  .\scripts\monitor.ps1 [-Port COM4] [-Baud 1000000]

param(
    [string]$Port = "COM4",
    [int]$Baud = 115200
)

. (Join-Path $PSScriptRoot 'env.ps1')

python -m serial.tools.miniterm $Port $Baud
