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

function Test-PairingTokenRequired {
  param(
    [Parameter(Mandatory)][string]$ConfigPath
  )

  $tokenRequiredText = (Get-IniValue -Path $ConfigPath -Section "net" -Key "token_required" -Default "true").ToLowerInvariant()
  $tokenRequired = ($tokenRequiredText -ne "false" -and $tokenRequiredText -ne "0")
  $bindAddress = Get-IniValue -Path $ConfigPath -Section "net" -Key "bind_address" -Default "127.0.0.1"
  return $tokenRequired -or ($bindAddress -and $bindAddress -ne "127.0.0.1")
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
        $normalized = $trimmed.ToLowerInvariant()
        # Rewrite without BOM if the file started with a UTF-8/UTF-16 BOM so C++ reads the same token.
        $rawBytes = [IO.File]::ReadAllBytes($TokenPath)
        $hasUtf8Bom = $rawBytes.Length -ge 3 -and $rawBytes[0] -eq 0xEF -and $rawBytes[1] -eq 0xBB -and $rawBytes[2] -eq 0xBF
        $hasUtf16Bom = $rawBytes.Length -ge 2 -and (
          ($rawBytes[0] -eq 0xFF -and $rawBytes[1] -eq 0xFE) -or
          ($rawBytes[0] -eq 0xFE -and $rawBytes[1] -eq 0xFF)
        )
        if ($hasUtf8Bom -or $hasUtf16Bom) {
          [IO.File]::WriteAllText($TokenPath, "$normalized`n", [System.Text.UTF8Encoding]::new($false))
        }
        return $normalized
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

function Stop-StaleStreamerProcesses {
  param(
    [Parameter(Mandatory)][int]$Port
  )

  $killedPids = New-Object 'System.Collections.Generic.HashSet[int]'

  # 1. Terminate any lingering usb-display.exe instances (including minimized/tray zombies).
  foreach ($proc in @(Get-Process -Name "usb-display" -ErrorAction SilentlyContinue)) {
    Write-Host "Stopping stale usb-display.exe (PID $($proc.Id))..."
    Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    [void]$killedPids.Add($proc.Id)
  }

  # 2. Check if any process is still listening on the configured TCP port.
  $listeners = @()
  try {
    $listeners = @(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
  } catch {
    $listeners = @()
  }

  foreach ($conn in $listeners) {
    $ownerPid = [int]$conn.OwningProcess
    if ($ownerPid -le 0 -or $killedPids.Contains($ownerPid)) { continue }
    $ownerProc = Get-Process -Id $ownerPid -ErrorAction SilentlyContinue
    if ($ownerProc -and $ownerProc.ProcessName -ieq "usb-display") {
      Write-Host "Stopping stale usb-display.exe holding port $Port (PID $ownerPid)..."
      Stop-Process -Id $ownerPid -Force -ErrorAction SilentlyContinue
      [void]$killedPids.Add($ownerPid)
    } else {
      $procLabel = if ($ownerProc) { "$($ownerProc.ProcessName) (PID $ownerPid)" } else { "PID $ownerPid" }
      throw "TCP port $Port is already in use by $procLabel. Close that process or choose another port."
    }
  }

  if ($killedPids.Count -gt 0) {
    $deadline = [DateTime]::UtcNow.AddSeconds(2)
    while ([DateTime]::UtcNow -lt $deadline) {
      $remaining = @(Get-Process -Name "usb-display" -ErrorAction SilentlyContinue)
      if ($remaining.Count -eq 0) { break }
      Start-Sleep -Milliseconds 100
    }
  }
}

function Set-AdbReverseTunnel {
  param(
    [Parameter(Mandatory)][string]$AdbPath,
    [Parameter(Mandatory)][string]$Serial,
    [Parameter(Mandatory)][int]$Port
  )

  $prevErrorAction = $ErrorActionPreference
  $ErrorActionPreference = "Continue"
  try {
    & $AdbPath -s $Serial reverse --remove-all 2>&1 | Out-Null
  } finally {
    $ErrorActionPreference = $prevErrorAction
  }

  & $AdbPath -s $Serial reverse "tcp:$Port" "tcp:$Port"
  if ($LASTEXITCODE -ne 0) {
    throw "Could not establish the ADB reverse tunnel on port $Port."
  }

  $reverseList = & $AdbPath -s $Serial reverse --list
  if ($LASTEXITCODE -ne 0) {
    throw "Could not verify active ADB reverse tunnels via 'adb reverse --list'."
  }
  $pattern = "tcp:$Port\s+tcp:$Port"
  $verified = @($reverseList | Where-Object { $_ -match $pattern })
  if ($verified.Count -eq 0) {
    throw "ADB reverse tunnel tcp:$Port -> tcp:$Port was not found in 'adb reverse --list'."
  }
  Write-Host "Verified ADB reverse tunnel: $($verified[0].Trim())"
}

function Start-UsbDisplayApp {
  param(
    [Parameter(Mandatory)][string]$AdbPath,
    [Parameter(Mandatory)][string]$Serial,
    [Parameter(Mandatory)][int]$Port,
    [string]$PairingToken = "",
    [string]$HostAddress = "",
    [string]$AppId = ""
  )

  if (-not $AppId) { $AppId = Get-UsbDisplayAppId }
  $targetHost = if ($HostAddress -and $HostAddress.Trim()) { $HostAddress.Trim() } else { "127.0.0.1" }

  # Explicitly force-stop the app first so stale TCP sockets never linger, then start
  # with -S + clear-top/single-top so Android always delivers the fresh port, host, and token.
  $prevErrorAction = $ErrorActionPreference
  $ErrorActionPreference = "Continue"
  try {
    & $AdbPath -s $Serial shell am force-stop $AppId 2>&1 | Out-Null

    $startArgs = @(
      "-s", $Serial, "shell", "am", "start",
      "-S", "--activity-clear-top", "--activity-single-top",
      "-n", "$AppId/.MainActivity",
      "--ei", "port", "$Port",
      "--es", "host", $targetHost
    )
    if ($PairingToken) { $startArgs += @("--es", "token", $PairingToken) }

    $amOutput = & $AdbPath @startArgs 2>&1
    $exitCode = $LASTEXITCODE
  } finally {
    $ErrorActionPreference = $prevErrorAction
  }

  if ($amOutput) {
    $amOutput | ForEach-Object { Write-Host $_ }
  }
  $outputText = ($amOutput | Out-String)
  if ($exitCode -ne 0 -or $outputText -match '(?m)^(Error|Exception)\b') {
    throw "Could not launch the USB Display app ($AppId) on the tablet."
  }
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
