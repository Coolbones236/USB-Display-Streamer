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
