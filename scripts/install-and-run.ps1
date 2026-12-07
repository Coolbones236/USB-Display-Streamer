param(
  [string]$Config = "",
  [string]$Serial = "",
  [int]$Port = 0,
  [string]$ApkPath = "",
  [switch]$SkipApkInstall
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "common.ps1")

$releaseRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$streamerPath = Join-Path $releaseRoot "usb-display.exe"
if (-not (Test-Path -LiteralPath $streamerPath -PathType Leaf)) {
  throw "Streamer not found: $streamerPath. Run this script from a packaged Windows release."
}

if (-not $Config) { $Config = Join-Path $releaseRoot "config.ini" }
if (-not [IO.Path]::IsPathRooted($Config)) { $Config = Join-Path $releaseRoot $Config }
if (-not (Test-Path -LiteralPath $Config -PathType Leaf)) { throw "Config file not found: $Config" }
$Config = (Resolve-Path -LiteralPath $Config).Path

$monitorMatch = Get-IniValue -Path $Config -Section "display" -Key "monitor_match"
if (-not $monitorMatch) { throw "Config [display] monitor_match is missing or empty." }
$configuredPort = Get-IniValue -Path $Config -Section "net" -Key "port" -Default "27183"
$parsedPort = 0
if (-not [int]::TryParse($configuredPort, [ref]$parsedPort)) {
  throw "Config [net] port must be an integer."
}
if ($Port -eq 0) { $Port = $parsedPort }
if ($Port -lt 1 -or $Port -gt 65535) { throw "Port must be in range 1..65535." }

$adbPath = Resolve-AdbPath
$device = Get-AdbDevice -AdbPath $adbPath -Serial $Serial
Write-Host "ADB connected: $($device.Serial)"

Write-Host "Checking for an attached virtual monitor matching '$monitorMatch'..."
$monitorOutput = & $streamerPath --list
if ($LASTEXITCODE -ne 0) { throw "usb-display.exe --list failed with exit code $LASTEXITCODE." }
$matchingMonitor = @($monitorOutput | Where-Object {
  $_ -match [regex]::Escape($monitorMatch) -and $_ -match '\battached\b'
})
if ($matchingMonitor.Count -eq 0) {
  $monitorOutput | ForEach-Object { Write-Host $_ }
  throw "No attached monitor matches '$monitorMatch'. Install/configure the Virtual Display Driver and enable the display in Virtual Driver Control, then check config.ini monitor_match."
}
Write-Host "Found virtual monitor: $($matchingMonitor[0].Trim())"

$apk = ""
if (-not $SkipApkInstall) {
  if ($ApkPath) {
    if (-not [IO.Path]::IsPathRooted($ApkPath)) { $ApkPath = Join-Path (Get-Location).Path $ApkPath }
    if (-not (Test-Path -LiteralPath $ApkPath -PathType Leaf)) { throw "APK not found: $ApkPath" }
    $apk = (Resolve-Path -LiteralPath $ApkPath).Path
  } else {
    $releaseApk = Join-Path $releaseRoot "app-debug.apk"
    if (Test-Path -LiteralPath $releaseApk -PathType Leaf) { $apk = $releaseApk }
  }
}

$streamerConfig = $Config
$temporaryConfig = ""
if ($Port -ne $parsedPort) {
  $configLines = [IO.File]::ReadAllLines($Config)
  $updatedLines = New-Object 'System.Collections.Generic.List[string]'
  $inNetSection = $false
  $netSectionFound = $false
  $portUpdated = $false
  foreach ($line in $configLines) {
    if ($line.Trim() -match '^\[([^\]]+)\]') {
      if ($inNetSection -and -not $portUpdated) {
        $updatedLines.Add("port = $Port")
        $portUpdated = $true
      }
      $inNetSection = $Matches[1] -eq "net"
      if ($inNetSection) { $netSectionFound = $true }
    }
    if ($inNetSection -and $line -match '^\s*port\s*=') {
      $prefix = [regex]::Match($line, '^\s*port\s*=\s*').Value
      $suffix = [regex]::Match($line, '[;#].*$').Value
      $line = "$prefix$Port $suffix"
      $portUpdated = $true
    }
    $updatedLines.Add($line)
  }
  if ($inNetSection -and -not $portUpdated) {
    $updatedLines.Add("port = $Port")
    $portUpdated = $true
  }
  if (-not $netSectionFound) {
    $updatedLines.Add("")
    $updatedLines.Add("[net]")
    $updatedLines.Add("port = $Port")
  }
  $temporaryConfig = Join-Path ([IO.Path]::GetTempPath()) ("usb-display-config-" + [guid]::NewGuid().ToString("N") + ".ini")
  [IO.File]::WriteAllLines($temporaryConfig, $updatedLines, [System.Text.UTF8Encoding]::new($false))
  $streamerConfig = $temporaryConfig
}

$reverseEstablished = $false
$streamerExitCode = 0
try {
  & (Join-Path $PSScriptRoot "adb_check.ps1") -Port $Port -Serial $device.Serial -AdbPath $adbPath
  $reverseEstablished = $true

  if ($apk) {
    Write-Host "Installing Android app from $apk..."
    & $adbPath -s $device.Serial install -r -d $apk
    if ($LASTEXITCODE -ne 0) { throw "ADB could not install the APK (exit code $LASTEXITCODE)." }
  }

  & $adbPath -s $device.Serial shell am start -n "com.example.usbdisplay/.MainActivity" --ei port $Port
  if ($LASTEXITCODE -ne 0) { throw "Could not launch the USB Display app on the tablet." }

  Write-Host "Starting streamer with config: $streamerConfig"
  Push-Location $releaseRoot
  try {
    & $streamerPath --config $streamerConfig --serial $device.Serial
    $streamerExitCode = $LASTEXITCODE
  } finally {
    Pop-Location
  }
} finally {
  try {
    if ($reverseEstablished) {
      Invoke-AdbSessionCleanup -AdbPath $adbPath -Serial $device.Serial -Port $Port
    }
  } finally {
    if ($temporaryConfig -and (Test-Path -LiteralPath $temporaryConfig)) {
      Remove-Item -LiteralPath $temporaryConfig
    }
  }
}
exit $streamerExitCode
