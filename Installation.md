# USB Display Streamer — Installation & Setup Guide

Turn an Android tablet into a low-latency wired external Windows monitor using a virtual display driver, NVIDIA NVENC hardware encoding, and an ADB USB reverse tunnel.

---

## Prerequisites

* **Windows PC:**
  * Windows 10 or Windows 11 with an NVIDIA GPU supporting NVENC (H.264/HEVC)
  * [Virtual-Display-Driver](https://github.com/itsmikethetech/Virtual-Display-Driver) by MikeTheTech installed
  * [Android SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools) (`adb.exe` on `PATH` or installed in `%LOCALAPPDATA%\Android\Sdk\platform-tools`)
* **Android Tablet:**
  * Android 7.0+ (`minSdk 24`, Android 11+ recommended for low-latency `MediaCodec` mode)
  * **Developer options** and **USB debugging** enabled
  * A reliable data-capable USB cable

---

## 1. Windows Setup

### A. Install and Configure the Virtual Display Driver
1. Download and install the latest release of **Virtual-Display-Driver** by MikeTheTech.
2. Open **Windows Settings > System > Display**.
3. Locate the new virtual display and set **Multiple displays** to **Extend these displays**.
4. Drag the virtual display box to match the physical position of your tablet relative to your existing monitors, then click **Apply**.
5. Set your desired resolution and refresh rate (for example, `1920x1080` or `1920x1200` at `60 Hz`).

### B. Extract the Windows Streamer
1. Download the `usb-display-windows` release archive (or GitHub Actions build artifact).
2. Extract it to a clean folder with no spaces, such as `C:\usb-display-windows`.
3. Verify the folder contains:
   * `usb-display.exe`
   * `config.ini`
   * Bundled FFmpeg / vcpkg `.dll` files (`avcodec`, `avutil`, `swscale`, etc.)
   * `scripts\common.ps1`, `scripts\adb_check.ps1`, and `scripts\run.ps1`

### C. Match the Virtual Monitor in `config.ini`
1. Open PowerShell or Command Prompt in your extracted streamer folder and list attached displays:
   ```powershell
   .\usb-display.exe --list
   ```
2. Edit `config.ini` and set `monitor_match` to part of the virtual monitor's name from that list.

---

## 2. Install and Run

1. Connect the tablet over USB and accept the USB debugging prompt.
2. Put `app-debug.apk` beside `launch.bat` (from the `usb-display-apk` build artifact).
3. Double-click `launch.bat`. It installs the app, sets up the USB tunnel, and starts streaming.

Use `-Serial <device-serial>` if more than one Android device is connected.
