# 🖥️ USB Display Streamer

**Use an Android tablet as a wired, low-latency extra monitor for a Windows PC.**

![Status](https://img.shields.io/badge/status-early%20WIP-orange)
![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20%E2%86%92%20Android%207.0%2B-blue)
![Encoder](https://img.shields.io/badge/encoder-NVIDIA%20NVENC-76B900)
![Protocol](https://img.shields.io/badge/transport-USB%20(ADB%20Reverse)-lightgrey)

A virtual monitor on your Windows PC is captured via **DXGI Desktop Duplication**, converted and encoded on the GPU with **NVENC** (H.264 or HEVC), and streamed over an `adb reverse` TCP tunnel to an Android app that decodes it with **MediaCodec**. Touch, stylus, mouse-style, and keyboard input travel back over the same connection and are injected directly into Windows.

> [!WARNING]
> **Early / Work in Progress:** The core path (`virtual monitor → NVENC → USB → tablet`, with touch input) has been verified on real hardware, but it has only been tested on a single PC/tablet pairing and some code paths are still marked `TODO(verify)`. Expect rough edges—please open an issue if you run into problems.

---

## 📑 Table of Contents

- [Requirements](#-requirements)
- [Quick Start (Packaged Release)](#-quick-start-packaged-release)
- [The Control Window](#-the-control-window)
- [Building from Source](#-building-from-source)
- [Configuration (`config.ini`)](#-configuration-configini)
- [Using the Tablet App](#-using-the-tablet-app)
- [Security](#-security)
- [Troubleshooting](#-troubleshooting)
- [Repository Layout](#-repository-layout)
- [Design Notes & Limitations](#-design-notes--limitations)
- [License](#-license)

---

## 📋 Requirements

### Windows PC
- **OS & GPU:** Windows 10 or 11 with an **NVIDIA GPU** supporting NVENC *(NVENC-only for now)*.
- **Virtual Display Driver:** Recommended: [Virtual-Display-Driver](https://github.com/itsmikethetech/Virtual-Display-Driver) by MikeTheTech (IddCx). Add a display mode matching `config.ini` (e.g., `1920x1200 @ 60`).
  - *Note:* Unsigned drivers may require Test Mode (`bcdedit /set testsigning on`, then reboot).
- **ADB:** Android `platform-tools` (`adb`) on your `PATH`, or located in `ANDROID_HOME` / `%LOCALAPPDATA%\Android\Sdk\platform-tools`.
- **Building from source (optional):** Visual Studio 2022+ (C++ desktop workload), CMake 3.24+, and FFmpeg with NVENC via vcpkg:
  ```powershell
  vcpkg install ffmpeg[nvcodec]:x64-windows
  ```

### Android Tablet
- **OS:** Android 7.0+ (`minSdk 24`). **Android 11+ recommended** for MediaCodec low-latency mode.
- **USB Debugging:** Developer options and USB debugging enabled (accept the *"Allow USB debugging"* prompt for your PC).
- **Cable:** A data-capable USB cable.
- **Building from source (optional):** Android Studio, or Gradle 8.9 with JDK 17.

---

## 🚀 Quick Start (Packaged Release)

1. **Set up the virtual monitor:** Install the virtual display driver. Open **Settings → System → Display**, set **Multiple displays** to **Extend**, and position the virtual monitor where you want it.
2. **Extract the release:** Unzip `usb-display-windows` to a folder **without spaces** (e.g., `C:\usb-display-windows`). Place `app-debug.apk` next to `launch.bat` if you want it installed automatically.
3. **Match your virtual monitor:** Run `usb-display.exe --list` and copy part of your virtual monitor's device string into `monitor_match` in `config.ini` (default: `Virtual Display Driver`).
4. **Launch:** Plug in your tablet and double-click `launch.bat`. It verifies `adb` and your device, installs the APK if present, launches the app with the correct port and pairing token, and starts the streamer. The reverse tunnel is cleaned up when the streamer exits.
5. **Move windows over:** Move a window onto the virtual monitor (e.g., `Win + Shift + Left/Right`) to see it on the tablet.

> [!NOTE]
> Dragging a browser tab directly onto the Android app window does not move it to the virtual monitor—move windows onto the extended virtual display instead.

### `launch.bat` Arguments
`launch.bat` forwards all arguments to `scripts\install-and-run.ps1`:

| Option | Meaning |
| :--- | :--- |
| `-ApkPath <file>` | APK to install (default: `app-debug.apk` beside the script) |
| `-SkipApkInstall` | Do not install an APK |
| `-Serial <serial>` | Pick a specific device when multiple are connected |
| `-Port <port>` | Override the port from `config.ini` |
| `-Config <file>` | Use a different config file |

---

## 🎛️ The Control Window

Starting `usb-display.exe` opens a compact host control window:

- **Display name / Port / Bitrate / Frame rate / Codec:** Main stream settings. *"Display name"* is a substring match against the virtual monitor's device string (same as `monitor_match` in `config.ini`).
- **Start Stream / Stop Stream:** Pause and resume streaming without quitting.
- **Save Config:** Writes values back to `config.ini` while preserving your comments and other keys. *(Changes take effect after restarting `usb-display.exe`.)*
- **Run ADB Check:** Verifies `adb`, the connected device, and the reverse tunnel.
- **Launch Android Viewer:** Opens the tablet app (`scripts\run.ps1 -ViewerOnly`) without starting a second streamer.
- **Status Bar:** Displays connection status, live FPS and bitrate, and the output of the last script.

---

## 🛠️ Building from Source

```powershell
# 1. Build PC streamer & run tests
cmake -S pc -B pc/build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build pc/build --config Release
ctest --test-dir pc/build -C Release --output-on-failure

# 2. Build & install Android app
# (No Gradle wrapper is checked in: open android/ in Android Studio once,
#  or run `gradle -p android wrapper`)
gradle -p android installDebug

# 3. Run
.\scripts\run.ps1
```

### Script & CLI Options
- **`scripts\run.ps1`:** Opens the installed tablet app and starts the streamer.
  - Options: `-Serial`, `-Port` (with `-ViewerOnly`), `-Executable <path>`, `-Config <path>`, `-ForceStopApp` (stops the tablet app on exit), `-ViewerOnly` (opens the app without starting the streamer).
- **`usb-display.exe`:** Accepts `--list` (print monitors and exit), `--config <path>`, and `--serial <serial>`.
- **CI:** `.github/workflows/build.yml` builds the APK and Windows release, runs the C++ tests, and syntax-checks the PowerShell scripts.

---

## ⚙️ Configuration (`config.ini`)

> [!IMPORTANT]
> Restart `usb-display.exe` after editing `config.ini`. Unknown keys and sections are rejected with their line numbers.

| Section | Key | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `[video]` | `width`, `height` | `1920`, `1200` | Mode applied to the virtual monitor (must be supported by the driver) |
| | `fps` | `60` | Stream/encode frame rate (`1–240`). Never encodes more than this per second |
| | `bitrate_kbps` | `20000` | Constant bitrate target (`100–200000`) |
| | `codec` | `h264` | `h264` or `hevc` (tablet must have a matching decoder) |
| `[display]` | `monitor_match` | `Virtual Display Driver` | Substring of the monitor's device string (`display_name` is also accepted) |
| | `apply_mode` | `true` | Set `width x height` on the virtual monitor at startup |
| | `display_hz` | `60` | Refresh rate for the virtual monitor (`24–360`). Applied rate is `max(display_hz, fps)` so a 30 fps stream doesn't slow Windows to 30 Hz |
| `[net]` | `port` | `27183` | TCP port on `127.0.0.1` (and on the tablet via `adb reverse`) |
| | `token_required` | `true` | Require the pairing token (see [Security](#-security)). Leave enabled |
| `[input]` | `enabled` | `true` | Inject touch, pen, mouse, and keyboard events into Windows |

---

## 📱 Using the Tablet App

- **Stats Overlay:** Press **Volume Up/Down** to toggle the stats overlay (FPS, decode time, RTT, bitrate). Always shown while disconnected, along with the reason.
- **Top-Left Pill:** Shows connection state with quick toggles for **Touch/Stylus ON/OFF** and **Reconnect**. Collapses to a small dot after a few seconds.
- **Bottom-Right USB Button:** Opens the control drawer:
  - Input modes: **Touch**, **Trackpad**, **Stylus**
  - On-screen keyboard & telemetry toggle
  - Shortcut keys: `Esc`, `Tab`, `Ctrl`, `Alt`, `Win`, `Del`, and arrow keys (`Ctrl`/`Alt`/`Win` latch until pressed again)
  - **Connect / Disconnect**
- **PC Console Output:** Prints a status line once per second (`fps`, `Mbps`, `encode ms`, `RTT`, `dropped frames`). *Note: Desktop Duplication only produces frames when the screen changes, so a static desktop will report fewer FPS than configured.*

---

## 🔒 Security

The streamer listens strictly on `127.0.0.1`, but any local program on the PC could still connect to that port and inject keyboard or touch events into Windows. To prevent unauthorized input, the tablet must present a **pairing token** in its first message:

- The token is 16 random bytes (32 hex digits) stored per Windows user at `%LOCALAPPDATA%\usb-display\token` (created automatically on first use).
- `run.ps1` and `install-and-run.ps1` pass the token to the app via an intent extra; the app saves a copy in its private storage so manual launches work afterward.
- If the app has never been launched via a script, it will lack the token, keep retrying, and the PC console will log `rejected client: missing or wrong pairing token`.
- **Rotating the token:** Delete the token file and relaunch through a script.
- Setting `token_required = false` disables this check and logs a warning. *(Note: Programs running as the same Windows user can read the token file, though they could already inject input as you.)*

---

## 🔧 Troubleshooting

| Symptom | Likely Cause / Fix |
| :--- | :--- |
| `[display] no attached monitor matching "..."` | Run `usb-display.exe --list`, ensure the virtual monitor is **Extended** (attached), and update `monitor_match`. |
| `[display] could not set WxH@Hz` | The driver doesn't offer that mode; add it in the driver settings or set `apply_mode = false`. |
| `adb not found` / `no device` / `unauthorized` / `offline` | Install `platform-tools`, check the USB cable and debugging settings, accept the tablet prompt, or replug. |
| `multiple ADB devices` | Pass `-Serial <serial>` (or `--serial`). |
| `NVENC encoder not found in this FFmpeg build` | Rebuild FFmpeg with `ffmpeg[nvcodec]` and verify you have an NVIDIA GPU. |
| `client does not support configured codec` | Your tablet lacks a hardware decoder for the chosen codec; switch to `h264`. |
| App shows `"Waiting for PC..."` forever | Streamer isn't running, tunnel is missing (**Run ADB Check**), or token mismatch (see [Security](#-security)). |
| `[capture] lost, re-initializing` | Normal during resolution changes, UAC/secure desktop prompts, or GPU resets; recovers automatically. |
| Low FPS on a quiet desktop | Expected—frames are only captured and sent when the screen updates. |
| Colours look slightly off | Video uses BT.709 limited range; please report your tablet model if this persists. |

---

## 📂 Repository Layout

```text
docs/protocol.md              # Wire format shared by both sides (read this first)
config.ini                    # PC-side settings
launch.bat                    # Double-click quick start (calls install-and-run.ps1)
scripts/
  adb_check.ps1               # Verifies adb, device, and reverse tunnel
  run.ps1                     # Opens the tablet app and runs the streamer
  install-and-run.ps1         # Installs an optional APK, then runs the streamer
  common.ps1                  # Shared helpers (INI reader, adb lookup, pairing token)
pc/
  src/                        # Windows C++ streamer
    capture.*                 # DXGI Desktop Duplication
    encoder.*                 # D3D11 video processor (BGRA→NV12) + FFmpeg NVENC
    server.*                  # TCP server, send queue, input/cursor messages
    adb.*                     # Device state + reverse tunnel (dedicated thread)
    auth.*                    # Pairing token handling
    display_manager.*         # Virtual monitor lookup and mode setting
    input.*                   # Touch/pen/mouse/keyboard injection
    config.* / stream_control.* # Config parsing and GUI save/validate logic
    gui_win32.*               # Host control window
  tests/                      # Config and server tests (run by CTest)
android/                      # Kotlin viewer (MediaCodec, SurfaceView)
```

---

## 🧠 Design Notes & Limitations

### Design Highlights
- **Low Latency:** No B-frames, no lookahead, infinite GOP with on-demand keyframes. The send queue holds at most 2 video frames; if the socket backs up, stale frames are dropped and a keyframe is requested. Frames stay on the GPU from capture through NVENC.
- **Frame Pacing:** The newest captured frame is encoded when the next `fps` slot is due, ensuring a 30 fps stream from a 60 Hz monitor always shows the latest picture.
- **Resilient Reconnects:** The streamer's accept loop, the app's 1-second retry loop, and the `adb` supervisor thread (which re-creates the reverse tunnel) allow seamless unplug/replug and restarts.
- **Touch Mapping:** The app letterboxes the video and sends normalized coordinates, which the PC maps directly to the virtual monitor's rectangle.
- **GPU Path:** The encoder uses D3D11 hardware frames with BGRA input to match the Desktop Duplication texture format.

### Known Limitations
- NVIDIA/NVENC only (no AMD/Intel encoder fallback yet).
- Single client over USB (`adb`) only: no Wi-Fi mode, no audio, no HDR.
- Settings saved from the control window require a restart to apply.
- No palm-rejection tuning yet.
- The Android package name is still `com.example.usbdisplay` and only debug APKs are built.

---

### 🐼 About Obinyx Labs

This project is developed and maintained by **[Obinyx Labs](https://obinyxlabs.com)** — an independent solo studio building purposeful automation tools, security utilities, and interactive software.

*Engineered with a purpose.*

* 🌐 **Website:** [obinyxlabs.com](https://obinyxlabs.com)
* 📫 **Contact:** [contact@obinyxlabs.com](mailto:contact@obinyxlabs.com)

---

## 📄 License

See [`LICENSE`](License.md). If you distribute builds, note that they bundle FFmpeg libraries, which carry their own license terms.
