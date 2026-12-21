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
$streamerPath = Resolve-StreamerExecutable -RootPath $releaseRoot

if (-not $Config) { $Config = Join-Path $releaseRoot "config.ini" }
if (-not [IO.Path]::IsPathRooted($Config)) { $Config = Join-Path $releaseRoot $Config }
if (-not (Test-Path -LiteralPath $Config -PathType Leaf)) { throw "Config file not found: $Config" }
$Config = (Resolve-Path -LiteralPath $Config).Path

$monitorMatch = Get-IniValue -Path $Config -Section "display" -Key "monitor_match"
if (-not $monitorMatch) { $monitorMatch = Get-IniValue -Path $Config -Section "display" -Key "display_name" }
if (-not $monitorMatch) { throw "Config [display] monitor_match is missing or empty." }
$configuredPort = Get-IniValue -Path $Config -Section "net" -Key "port" -Default "27183"
$parsedPort = 0
if (-not [int]::TryParse($configuredPort, [ref]$parsedPort)) {
  throw "Config [net] port must be an integer."
}
if ($Port -eq 0) { $Port = $parsedPort }
if ($Port -lt 1 -or $Port -gt 65535) { throw "Port must be in range 1..65535." }

$tokenRequiredText = (Get-IniValue -Path $Config -Section "net" -Key "token_required" -Default "true").ToLowerInvariant()
$tokenRequired = ($tokenRequiredText -ne "false" -and $tokenRequiredText -ne "0")
$pairingToken = if ($tokenRequired) { Get-OrCreatePairingToken } else { "" }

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
    $apkCandidates = @(
      (Join-Path $releaseRoot "app-release.apk"),
      (Join-Path $releaseRoot "app-debug.apk"),
      (Join-Path $releaseRoot "android\app\build\outputs\apk\debug\app-debug.apk")
    )
    foreach ($candidate in $apkCandidates) {
      if (Test-Path -LiteralPath $candidate -PathType Leaf) {
        $apk = (Resolve-Path -LiteralPath $candidate).Path
        break
      }
    }
  }
}

$streamerConfig = $Config
$temporaryConfig = ""
if ($Port -ne $parsedPort) {
  $temporaryConfig = New-PortOverrideConfig -ConfigPath $Config -Port $Port
  $streamerConfig = $temporaryConfig
}

$appId = Get-UsbDisplayAppId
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

  $startArgs = @("-s", $device.Serial, "shell", "am", "start", "-n", "$appId/.MainActivity", "--ei", "port", "$Port")
  if ($pairingToken) { $startArgs += @("--es", "token", $pairingToken) }
  & $adbPath @startArgs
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
