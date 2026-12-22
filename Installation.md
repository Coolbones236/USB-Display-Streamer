# USB Display Streamer — Installation & Setup Guide

Turn an Android tablet into a plug-and-play, low-latency wired (or encrypted Wi-Fi/LAN) extra Windows monitor using a virtual display driver, hardware video encoding (NVENC / AMF / QSV / Media Foundation / x264), and an ADB USB reverse tunnel.

---

## Prerequisites

* **Windows PC:**
  * Windows 10 or Windows 11 (hardware encoding auto-selects NVIDIA NVENC, AMD AMF, Intel QSV, or Windows Media Foundation, with software x264 fallback)
  * [Virtual-Display-Driver](https://github.com/itsmikethetech/Virtual-Display-Driver) by MikeTheTech installed
  * [Android SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools) (`adb.exe` on `PATH`, or in `ANDROID_HOME` / `%LOCALAPPDATA%\Android\Sdk\platform-tools`)
* **Android Tablet:**
  * Android 7.0+ (`minSdk 24`; Android 11+ recommended for low-latency `MediaCodec` mode)
  * **Developer options** and **USB debugging** enabled
  * A reliable data-capable USB cable

---

## 1. Windows Setup

### A. Install and Arrange the Virtual Display Driver
1. Download and install the latest release of **Virtual-Display-Driver** by MikeTheTech.
2. Open **Windows Settings → System → Display**.
3. Locate the new virtual display and set **Multiple displays** to **Extend these displays**.
4. Drag the virtual display box so it snaps **flush (no gap)** against one of your existing monitors, then click **Apply**.
   * *Tip:* If there is even a small gap between monitors, dragging windows with the mouse won't cross into the virtual display (the Host Activity Log will also warn you if a gap is detected). You can always snap any active window onto the tablet with **`Win + Shift + Right`** / **`Win + Shift + Left`**.
5. Set a starting resolution (e.g., `1920x1080` or `1920x1200 @ 60 Hz`), or enable **Match Tablet Size** inside the Host Control Window to automatically match your tablet's native aspect ratio and refresh rate.

### B. Extract the Release Bundle
1. Download **`usb-display-bundle.zip`** from GitHub Releases (or the `bundle` artifact from GitHub Actions).
2. Extract it to a clean folder without spaces, such as `C:\usb-display`.
3. Verify the folder contains:
   * `usb-display.exe`
   * `config.ini`
   * `launch.bat` and `scripts\` (`common.ps1`, `adb_check.ps1`, `run.ps1`, `install-and-run.ps1`)
   * Bundled FFmpeg `.dll` files (`avcodec`, `avutil`, etc.)
   * `app-release.apk` and/or `app-debug.apk`

---

## 2. Plug-and-Play Launch (USB)

1. Plug your tablet into the PC via USB and accept the **Allow USB debugging** prompt on the tablet.
2. Double-click **`usb-display.exe`** directly (or **`launch.bat`**).
   * `usb-display.exe` automatically finds `config.ini`, checks ADB, installs the bundled APK onto the tablet if it isn't installed yet, creates and verifies the `adb reverse` tunnel, pushes your per-user pairing token (`%LOCALAPPDATA%\usb-display\token`), and opens the tablet viewer.
   * Only **one active instance** can run at a time—launching again simply restores the open window. Clicking **`X`** cleanly stops streaming, releases port `27183`, and exits the program immediately.
3. Optional: check **Start with Windows (minimized to tray)** in the Host Control Window so plugging in your tablet anytime connects automatically without opening anything manually.

> **Switching between Debug and Release APKs:** Android blocks overwriting an APK signed with a different key (`INSTALL_FAILED_UPDATE_INCOMPATIBLE`). Run `adb uninstall com.obinyxlabs.usbdisplay` once, then relaunch.

---

## 3. Optional Wi-Fi / LAN Setup (AES-128-GCM Encrypted)

1. In the Host Control Window, check **Allow LAN / Wi-Fi** and click **Apply & Save**.
   * Allow `usb-display.exe` through Windows Defender Firewall on Private networks if prompted.
2. Note the IP address and port shown next to **LAN Target** (e.g., `192.168.1.42:27183`).
3. Pair the tablet using either method:
   * **Easiest (with USB plugged in once):** Run:
     ```powershell
     .\scripts\run.ps1 -ViewerOnly -HostAddress <PC_LAN_IP>
     ```
     Then unplug USB—the tablet stays connected over encrypted Wi-Fi.
   * **Manual (no USB):** Click **Copy Pairing Token** in the Host Control Window, open the **USB** drawer on the tablet → tap **Host**, enter your PC's LAN IP, port, and paste the 32-hex pairing token, then tap **Connect**.

---

## 4. Building from Source (Optional)

### Windows PC Streamer
```powershell
vcpkg install "ffmpeg[nvcodec,amf,qsv,gpl,x264]:x64-windows"
cmake -S pc -B pc\build -A x64 -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake
cmake --build pc\build --config Release
ctest --test-dir pc\build -C Release --output-on-failure
```

### Android Tablet App
No separate Gradle installation is required—use the checked-in Gradle 8.9 wrapper (requires **JDK 17** and **Android SDK Platform 35**):
```powershell
.\android\gradlew.bat -p android testDebugUnitTest assembleDebug assembleRelease --no-daemon
```
Or open the `android\` folder directly in **Android Studio** and click **Run (▶)**.
