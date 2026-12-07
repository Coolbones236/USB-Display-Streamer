param(
  [int]$Port = 27183,
  [string]$Serial = "",
  [string]$AdbPath = ""
)

. (Join-Path $PSScriptRoot "common.ps1")

if ($Port -lt 1 -or $Port -gt 65535) { throw "Port must be in range 1..65535." }
if (-not $AdbPath) { $AdbPath = Resolve-AdbPath }
$device = Get-AdbDevice -AdbPath $AdbPath -Serial $Serial

& $AdbPath -s $device.Serial reverse "tcp:$Port" "tcp:$Port"
if ($LASTEXITCODE -ne 0) { throw "Could not establish the ADB reverse tunnel on port $Port." }
Write-Host "Reverse tunnel set: tablet 127.0.0.1:$Port -> PC 127.0.0.1:$Port"
Write-Host "ADB connected: $($device.Serial)"
