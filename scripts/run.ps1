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

$tokenRequired = Test-PairingTokenRequired -ConfigPath $Config
$pairingToken = if ($tokenRequired) { Get-OrCreatePairingToken } else { "" }

$streamerConfig = $Config
$temporaryConfig = ""
if (-not $ViewerOnly -and $port -ne $configuredPort) {
  $temporaryConfig = New-PortOverrideConfig -ConfigPath $Config -Port $port
  $streamerConfig = $temporaryConfig
}

$adbPath = ""
$device = $null
try {
  $adbPath = Resolve-AdbPath
  $device = Get-AdbDevice -AdbPath $adbPath -Serial $Serial
  Write-Host "ADB connected: $($device.Serial)"
} catch {
  if ($ViewerOnly -or $Serial) { throw }
  Write-Warning "$($_.Exception.Message)"
  Write-Host "Opening USB Display anyway - plug in your tablet anytime and it will auto-connect."
}

$appId = Get-UsbDisplayAppId
$reverseEstablished = $false
$streamerExitCode = 0
try {
  if (-not $ViewerOnly) {
    Stop-StaleStreamerProcesses -Port $port
  }

  if ($device) {
    Set-AdbReverseTunnel -AdbPath $adbPath -Serial $device.Serial -Port $port
    $reverseEstablished = $true

    $appPath = & $adbPath -s $device.Serial shell pm path $appId
    if ($LASTEXITCODE -eq 0 -and $appPath) {
      Start-UsbDisplayApp -AdbPath $adbPath -Serial $device.Serial -Port $port -PairingToken $pairingToken -HostAddress $HostAddress -AppId $appId
    } else {
      Write-Warning "USB Display app ($appId) is not installed; install and open it on the tablet."
    }
  }

  if (-not $ViewerOnly) {
    Write-Host "Starting streamer with config: $streamerConfig"
    Push-Location $repoRoot
    try {
      $streamerArgs = @("--config", $streamerConfig)
      if ($device) { $streamerArgs += @("--serial", $device.Serial) }
      & $Executable @streamerArgs
      $streamerExitCode = $LASTEXITCODE
    } finally {
      Pop-Location
    }
  }
} finally {
  try {
    if ($reverseEstablished -and $device -and -not $ViewerOnly) {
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
