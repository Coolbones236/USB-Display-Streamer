param([int]$Port = 27183)

$adb = Get-Command adb -ErrorAction SilentlyContinue
if (-not $adb) { Write-Error "adb not found on PATH. Install Android platform-tools."; exit 1 }

adb start-server | Out-Null
$lines = adb devices | Select-Object -Skip 1 | Where-Object { $_.Trim() }
if (-not $lines) { Write-Error "No device. Plug in the tablet and enable USB debugging."; exit 2 }

foreach ($l in $lines) {
  $parts = $l -split "\s+"
  switch ($parts[1]) {
    "device"       { Write-Host "OK: $($parts[0]) is connected." }
    "unauthorized" { Write-Error "$($parts[0]) is unauthorized. Accept the prompt on the tablet."; exit 3 }
    "offline"      { Write-Error "$($parts[0]) is offline. Re-plug the cable or run 'adb kill-server'."; exit 4 }
    default        { Write-Warning "$($parts[0]): state '$($parts[1])'" }
  }
}

adb reverse "tcp:$Port" "tcp:$Port"
Write-Host "Reverse tunnel set: tablet 127.0.0.1:$Port -> PC 127.0.0.1:$Port"
adb reverse --list
