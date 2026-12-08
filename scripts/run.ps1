param(
  [string]$Executable = "",
  [string]$Config = "",
  [string]$Serial = "",
  [switch]$ForceStopApp,
  [switch]$ViewerOnly,
  [int]$Port = 0
)

. (Join-Path $PSScriptRoot "common.ps1")

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $Config) { $Config = Join-Path $repoRoot "config.ini" }
if (-not [IO.Path]::IsPathRooted($Config)) { $Config = Join-Path $repoRoot $Config }
if (-not (Test-Path -LiteralPath $Config)) { throw "Config file not found: $Config" }
$Config = (Resolve-Path -LiteralPath $Config).Path

if (-not $ViewerOnly -and -not $Executable) {
  $buildExecutable = Join-Path $repoRoot "pc\build\Release\usb-display.exe"
  $packagedExecutable = Join-Path $repoRoot "usb-display.exe"
  $Executable = if (Test-Path -LiteralPath $buildExecutable) { $buildExecutable } else { $packagedExecutable }
}
if (-not $ViewerOnly) {
  if (-not [IO.Path]::IsPathRooted($Executable)) { $Executable = Join-Path $repoRoot $Executable }
  if (-not (Test-Path -LiteralPath $Executable)) {
    throw "Streamer not found: $Executable. Build it first or pass -Executable."
  }
  $Executable = (Resolve-Path -LiteralPath $Executable).Path
}

if ($ViewerOnly -and $Port -gt 0) {
  $port = $Port
} else {
  $portText = Get-IniValue -Path $Config -Section "net" -Key "port" -Default "27183"
  $port = 0
  if (-not [int]::TryParse($portText, [ref]$port)) { throw "Config [net] port must be an integer." }
}
if ($port -lt 1 -or $port -gt 65535) { throw "Config [net] port must be in range 1..65535." }

$adbPath = Resolve-AdbPath
$device = Get-AdbDevice -AdbPath $adbPath -Serial $Serial
Write-Host "ADB connected: $($device.Serial)"

$reverseEstablished = $false
try {
  & $adbPath -s $device.Serial reverse "tcp:$port" "tcp:$port"
  if ($LASTEXITCODE -ne 0) { throw "Could not establish the ADB reverse tunnel on port $port." }
  $reverseEstablished = $true

  $appPath = & $adbPath -s $device.Serial shell pm path com.example.usbdisplay
  if ($LASTEXITCODE -eq 0 -and $appPath) {
    & $adbPath -s $device.Serial shell am force-stop com.example.usbdisplay
    if ($LASTEXITCODE -ne 0) { throw "Could not stop the existing USB Display app." }
    & $adbPath -s $device.Serial shell am start -n "com.example.usbdisplay/.MainActivity" --ei port $port
    if ($LASTEXITCODE -ne 0) { throw "Could not launch the USB Display app on the tablet." }
  } else {
    Write-Warning "USB Display app is not installed; install and open it on the tablet."
  }

  if (-not $ViewerOnly) {
    Write-Host "Starting streamer with config: $Config"
    Push-Location $repoRoot
    try {
      & $Executable --config $Config --serial $device.Serial
      $streamerExitCode = $LASTEXITCODE
    } finally {
      Pop-Location
    }
  }
} finally {
  if ($reverseEstablished -and -not $ViewerOnly) {
    Invoke-AdbSessionCleanup -AdbPath $adbPath -Serial $device.Serial -Port $port -ForceStopApp:$ForceStopApp
  }
}
if ($ViewerOnly) { exit 0 }
exit $streamerExitCode
