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

$appId = Get-UsbDisplayAppId
$appPath = & $AdbPath -s $device.Serial shell pm path $appId
if ($LASTEXITCODE -eq 0 -and $appPath) {
  Write-Host "Android viewer installed: $appId"
} else {
  Write-Warning "Android viewer ($appId) is not installed on $($device.Serial)."
}

try {
  $tokenPath = Get-PairingTokenPath
  if (Test-Path -LiteralPath $tokenPath -PathType Leaf) {
    $content = (Get-Content -LiteralPath $tokenPath -Raw -ErrorAction SilentlyContinue)
    if ($content -and $content.Trim() -match '^[0-9a-fA-F]{32}$') {
      Write-Host "Pairing token ready: $tokenPath"
    } else {
      Write-Warning "Pairing token file at $tokenPath is invalid and will be regenerated on next launch."
    }
  } else {
    Write-Host "Pairing token not created yet (will be generated automatically on first launch)."
  }
} catch {
  Write-Warning "Could not check pairing token path: $_"
}
