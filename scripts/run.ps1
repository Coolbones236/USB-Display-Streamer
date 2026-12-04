param(
  [string]$Executable = "",
  [string]$Config = "",
  [string]$Serial = "",
  [switch]$ForceStopApp
)

. (Join-Path $PSScriptRoot "common.ps1")

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $Config) { $Config = Join-Path $repoRoot "config.ini" }
if (-not [IO.Path]::IsPathRooted($Config)) { $Config = Join-Path $repoRoot $Config }
if (-not (Test-Path -LiteralPath $Config)) { throw "Config file not found: $Config" }
$Config = (Resolve-Path -LiteralPath $Config).Path

if (-not $Executable) {
  $buildExecutable = Join-Path $repoRoot "pc\build\Release\usb-display.exe"
  $packagedExecutable = Join-Path $repoRoot "usb-display.exe"
  $Executable = if (Test-Path -LiteralPath $buildExecutable) { $buildExecutable } else { $packagedExecutable }
}
if (-not [IO.Path]::IsPathRooted($Executable)) { $Executable = Join-Path $repoRoot $Executable }
if (-not (Test-Path -LiteralPath $Executable)) {
  throw "Streamer not found: $Executable. Build it first or pass -Executable."
}
$Executable = (Resolve-Path -LiteralPath $Executable).Path

$port = 27183
$inNetSection = $false
foreach ($line in Get-Content -LiteralPath $Config) {
  $trimmed = $line.Trim()
  if ($trimmed -match '^\[net\]\s*(?:[;#].*)?$') { $inNetSection = $true; continue }
  if ($trimmed -match '^\[') { $inNetSection = $false }
  if ($inNetSection -and $trimmed -match '^port\s*=') {
    $portText = ($trimmed -split '=', 2)[1] -replace '[;#].*$', ''
    $parsedPort = 0
    if (-not [int]::TryParse($portText.Trim(), [ref]$parsedPort)) {
      throw "Config [net] port must be an integer."
    }
    $port = $parsedPort
    break
  }
}
if ($port -lt 1 -or $port -gt 65535) { throw "Config [net] port must be in range 1..65535." }

$adb = Get-Command adb -ErrorAction SilentlyContinue
if (-not $adb) { throw "adb not found on PATH. Install Android platform-tools." }
$adbPath = $adb.Source

& $adbPath start-server | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Could not start the ADB server." }
$deviceOutput = & $adbPath devices
if ($LASTEXITCODE -ne 0) { throw "Could not query ADB devices." }
$devices = @(
  foreach ($line in ($deviceOutput | Select-Object -Skip 1)) {
    if ($line -match '^\s*(\S+)\s+(\S+)\s*$') {
      [PSCustomObject]@{ Serial = $Matches[1]; State = $Matches[2] }
    }
  }
)

if ($Serial) {
  $device = $devices | Where-Object Serial -eq $Serial | Select-Object -First 1
  if (-not $device) { throw "ADB device '$Serial' was not found." }
  if ($device.State -ne "device") { throw "ADB device '$Serial' is $($device.State). Unlock the tablet and authorize USB debugging." }
} else {
  $connected = @($devices | Where-Object State -eq "device")
  if ($connected.Count -eq 0) {
    $states = ($devices | ForEach-Object { "$($_.Serial): $($_.State)" }) -join ", "
    if ($states) { throw "No authorized ADB device. Check the tablet prompt/status: $states" }
    throw "No ADB device found. Plug in the tablet and enable USB debugging."
  }
  if ($connected.Count -gt 1) {
    throw "Multiple ADB devices found. Rerun with -Serial <device-serial>."
  }
  $device = $connected[0]
}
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

  Write-Host "Starting streamer with config: $Config"
  Push-Location $repoRoot
  try {
    & $Executable --config $Config --serial $device.Serial
    $streamerExitCode = $LASTEXITCODE
  } finally {
    Pop-Location
  }
} finally {
  if ($reverseEstablished) {
    Invoke-AdbSessionCleanup -AdbPath $adbPath -Serial $device.Serial -Port $port -ForceStopApp:$ForceStopApp
  }
}
exit $streamerExitCode
