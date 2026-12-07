function Get-IniValue {
  param(
    [Parameter(Mandatory)][string]$Path,
    [Parameter(Mandatory)][string]$Section,
    [Parameter(Mandatory)][string]$Key,
    [string]$Default = ""
  )

  $inSection = $false
  foreach ($line in Get-Content -LiteralPath $Path) {
    $trimmed = $line.Trim()
    if ($trimmed -match '^\[([^\]]+)\]') {
      $inSection = $Matches[1] -eq $Section
      continue
    }
    if ($inSection -and $trimmed -match ('^' + [regex]::Escape($Key) + '\s*=')) {
      return (($trimmed -split '=', 2)[1] -replace '[;#].*$', '').Trim()
    }
  }
  return $Default
}

function Resolve-AdbPath {
  $adbCommand = Get-Command adb.exe -ErrorAction SilentlyContinue
  if (-not $adbCommand) { $adbCommand = Get-Command adb -ErrorAction SilentlyContinue }
  if ($adbCommand) { return $adbCommand.Source }

  $sdkRoots = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT)
  if ($env:LOCALAPPDATA) { $sdkRoots += (Join-Path $env:LOCALAPPDATA "Android\Sdk") }
  foreach ($sdkRoot in $sdkRoots) {
    if (-not $sdkRoot) { continue }
    $candidate = Join-Path $sdkRoot "platform-tools\adb.exe"
    if (Test-Path -LiteralPath $candidate -PathType Leaf) {
      return (Resolve-Path -LiteralPath $candidate).Path
    }
  }
  throw "adb.exe not found. Install Android platform-tools or add adb to PATH, ANDROID_HOME, or ANDROID_SDK_ROOT."
}

function Get-AdbDevice {
  param(
    [Parameter(Mandatory)][string]$AdbPath,
    [string]$Serial = ""
  )

  & $AdbPath start-server | Out-Null
  if ($LASTEXITCODE -ne 0) { throw "Could not start the ADB server." }
  $deviceOutput = & $AdbPath devices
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
    if ($device.State -ne "device") {
      throw "ADB device '$Serial' is $($device.State). Unlock the tablet and authorize USB debugging."
    }
    return $device
  }

  $connected = @($devices | Where-Object State -eq "device")
  if ($connected.Count -eq 0) {
    $states = ($devices | ForEach-Object { "$($_.Serial): $($_.State)" }) -join ", "
    if ($states) { throw "No authorized ADB device. Check the tablet prompt/status: $states" }
    throw "No ADB device found. Plug in the tablet and enable USB debugging."
  }
  if ($connected.Count -gt 1) {
    throw "Multiple ADB devices found. Rerun with -Serial <device-serial>."
  }
  return $connected[0]
}

function Invoke-AdbSessionCleanup {
  param(
    [Parameter(Mandatory)][string]$AdbPath,
    [Parameter(Mandatory)][string]$Serial,
    [Parameter(Mandatory)][int]$Port,
    [switch]$ForceStopApp
  )

  & $AdbPath -s $Serial reverse --remove "tcp:$Port" | Out-Null
  if ($LASTEXITCODE -ne 0) {
    Write-Warning "Could not remove the ADB reverse tunnel on port $Port."
  }

  if ($ForceStopApp) {
    & $AdbPath -s $Serial shell am force-stop com.example.usbdisplay | Out-Null
    if ($LASTEXITCODE -ne 0) {
      Write-Warning "Could not stop the USB Display app on the tablet."
    }
  }
}
