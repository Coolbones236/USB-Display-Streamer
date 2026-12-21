param(
  [string]$Executable = "",
  [string]$Config = "",
  [string]$Serial = "",
  [switch]$ForceStopApp,
  [switch]$ViewerOnly,
  [int]$Port = 0,
  [string]$HostAddress = ""
)

. (Join-Path $PSScriptRoot "common.ps1")

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $Config) { $Config = Join-Path $repoRoot "config.ini" }
if (-not [IO.Path]::IsPathRooted($Config)) { $Config = Join-Path $repoRoot $Config }
if (-not (Test-Path -LiteralPath $Config)) { throw "Config file not found: $Config" }
$Config = (Resolve-Path -LiteralPath $Config).Path

if (-not $ViewerOnly) {
  $Executable = Resolve-StreamerExecutable -RootPath $repoRoot -Executable $Executable
}

$portText = Get-IniValue -Path $Config -Section "net" -Key "port" -Default "27183"
$configuredPort = 0
if (-not [int]::TryParse($portText, [ref]$configuredPort)) {
  throw "Config [net] port must be an integer."
}
$port = if ($Port -gt 0) { $Port } else { $configuredPort }
if ($port -lt 1 -or $port -gt 65535) { throw "Config [net] port must be in range 1..65535." }

$tokenRequiredText = (Get-IniValue -Path $Config -Section "net" -Key "token_required" -Default "true").ToLowerInvariant()
$tokenRequired = ($tokenRequiredText -ne "false" -and $tokenRequiredText -ne "0")
$pairingToken = if ($tokenRequired) { Get-OrCreatePairingToken } else { "" }

$streamerConfig = $Config
$temporaryConfig = ""
if (-not $ViewerOnly -and $port -ne $configuredPort) {
  $temporaryConfig = New-PortOverrideConfig -ConfigPath $Config -Port $port
  $streamerConfig = $temporaryConfig
}

$adbPath = Resolve-AdbPath
$device = Get-AdbDevice -AdbPath $adbPath -Serial $Serial
Write-Host "ADB connected: $($device.Serial)"

$appId = Get-UsbDisplayAppId
$reverseEstablished = $false
$streamerExitCode = 0
try {
  & $adbPath -s $device.Serial reverse "tcp:$port" "tcp:$port"
  if ($LASTEXITCODE -ne 0) { throw "Could not establish the ADB reverse tunnel on port $port." }
  $reverseEstablished = $true

  $appPath = & $adbPath -s $device.Serial shell pm path $appId
  if ($LASTEXITCODE -eq 0 -and $appPath) {
    $startArgs = @("-s", $device.Serial, "shell", "am", "start", "-n", "$appId/.MainActivity", "--ei", "port", "$port")
    if ($pairingToken) { $startArgs += @("--es", "token", $pairingToken) }
    if ($HostAddress) { $startArgs += @("--es", "host", $HostAddress) }
    & $adbPath @startArgs
    if ($LASTEXITCODE -ne 0) { throw "Could not launch the USB Display app on the tablet." }
  } else {
    Write-Warning "USB Display app ($appId) is not installed; install and open it on the tablet."
  }

  if (-not $ViewerOnly) {
    Write-Host "Starting streamer with config: $streamerConfig"
    Push-Location $repoRoot
    try {
      & $Executable --config $streamerConfig --serial $device.Serial
      $streamerExitCode = $LASTEXITCODE
    } finally {
      Pop-Location
    }
  }
} finally {
  try {
    if ($reverseEstablished -and -not $ViewerOnly) {
      Invoke-AdbSessionCleanup -AdbPath $adbPath -Serial $device.Serial -Port $port -ForceStopApp:$ForceStopApp
    }
  } finally {
    if ($temporaryConfig -and (Test-Path -LiteralPath $temporaryConfig)) {
      Remove-Item -LiteralPath $temporaryConfig
    }
  }
}
if ($ViewerOnly) { exit 0 }
exit $streamerExitCode
