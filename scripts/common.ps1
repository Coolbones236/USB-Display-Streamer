$script:UsbDisplayAppId = "com.obinyxlabs.usbdisplay"

function Get-UsbDisplayAppId {
  return $script:UsbDisplayAppId
}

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

function Resolve-StreamerExecutable {
  param(
    [Parameter(Mandatory)][string]$RootPath,
    [string]$Executable = ""
  )

  if ($Executable) {
    if (-not [IO.Path]::IsPathRooted($Executable)) {
      $Executable = Join-Path $RootPath $Executable
    }
    if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) {
      throw "Streamer not found: $Executable. Build it first or pass -Executable."
    }
    return (Resolve-Path -LiteralPath $Executable).Path
  }

  $packagedExecutable = Join-Path $RootPath "usb-display.exe"
  $buildExecutable = Join-Path $RootPath "pc\build\Release\usb-display.exe"
  $candidate = if (Test-Path -LiteralPath $buildExecutable -PathType Leaf) {
    $buildExecutable
  } elseif (Test-Path -LiteralPath $packagedExecutable -PathType Leaf) {
    $packagedExecutable
  } else {
    $packagedExecutable
  }

  if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
    throw "Streamer not found (checked $buildExecutable and $packagedExecutable). Build it first or pass -Executable."
  }
  return (Resolve-Path -LiteralPath $candidate).Path
}

function New-PortOverrideConfig {
  param(
    [Parameter(Mandatory)][string]$ConfigPath,
    [Parameter(Mandatory)][int]$Port
  )

  $configLines = [IO.File]::ReadAllLines($ConfigPath)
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
      $line = if ($suffix) { "$prefix$Port $suffix" } else { "$prefix$Port" }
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
  $tempPath = Join-Path ([IO.Path]::GetTempPath()) ("usb-display-config-" + [guid]::NewGuid().ToString("N") + ".ini")
  [IO.File]::WriteAllLines($tempPath, $updatedLines, [System.Text.UTF8Encoding]::new($false))
  return $tempPath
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

function Get-PairingTokenPath {
  if (-not $env:LOCALAPPDATA) {
    throw "LOCALAPPDATA is not set; cannot resolve pairing token path."
  }
  return (Join-Path $env:LOCALAPPDATA "usb-display\token")
}

function Get-OrCreatePairingToken {
  param(
    [string]$TokenPath = ""
  )

  if (-not $TokenPath) { $TokenPath = Get-PairingTokenPath }

  if (Test-Path -LiteralPath $TokenPath -PathType Leaf) {
    $existing = (Get-Content -LiteralPath $TokenPath -Raw -ErrorAction SilentlyContinue)
    if ($existing) {
      $trimmed = $existing.Trim()
      if ($trimmed -match '^[0-9a-fA-F]{32}$') {
        return $trimmed.ToLowerInvariant()
      }
    }
  }

  $dir = Split-Path -Parent $TokenPath
  if ($dir -and -not (Test-Path -LiteralPath $dir -PathType Container)) {
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
  }

  $bytes = New-Object byte[] 16
  $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
  try {
    $rng.GetBytes($bytes)
  } finally {
    $rng.Dispose()
  }
  $hex = ([BitConverter]::ToString($bytes) -replace '-', '').ToLowerInvariant()
  [IO.File]::WriteAllText($TokenPath, "$hex`n", [System.Text.UTF8Encoding]::new($false))
  return $hex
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
    $appId = Get-UsbDisplayAppId
    & $AdbPath -s $Serial shell am force-stop $appId | Out-Null
    if ($LASTEXITCODE -ne 0) {
      Write-Warning "Could not stop the USB Display app on the tablet."
    }
  }
}
