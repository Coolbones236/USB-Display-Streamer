# 🖥️ USB Display Streamer

**Use an Android tablet as a plug-and-play, low-latency extra monitor for a Windows PC.**

![Version](https://img.shields.io/badge/release-v1.0.0-brightgreen)
![Platform](https://img.shields.io/badge/platform-Windows%2010%2F11%20%E2%86%92%20Android%207.0%2B-blue)
![Encoder](https://img.shields.io/badge/encoder-NVENC%20%7C%20AMF%20%7C%20QSV%20%7C%20MF%20%7C%20x264-76B900)
![Transport](https://img.shields.io/badge/transport-USB%20%7C%20Encrypted%20LAN-lightgrey)

A virtual monitor on your Windows PC is captured via **DXGI Desktop Duplication** (with instant GDI baseline capture on idle displays), converted on the GPU (BT.709 NV12), encoded with hardware acceleration (**NVENC**, **AMD AMF**, **Intel QSV**, **Media Foundation**, or software **x264/x265** fallback with adaptive bitrate), and streamed—alongside **WASAPI loopback PC audio**—over an `adb reverse` USB tunnel or **AES-128-GCM encrypted LAN/Wi-Fi** to an Android app that decodes video with **MediaCodec**. Touch, stylus (with pressure, tilt, and palm rejection), trackpad, mouse, and physical/on-screen keyboard input travel back over the same connection and are injected natively into Windows.

---

## 📑 Table of Contents

- [Requirements](#-requirements)
- [Quick Start (Plug-and-Play)](#-quick-start-plug-and-play)
- [The Control Window](#-the-control-window)
- [Building from Source](#-building-from-source)
- [Configuration (`config.ini`)](#-configuration-configini)
- [Using the Tablet App](#-using-the-tablet-app)
- [Security & LAN Encryption](#-security--lan-encryption)
- [Troubleshooting](#-troubleshooting)
- [Repository Layout](#-repository-layout)
- [Design Notes & Limitations](#-design-notes--limitations)
- [License](#-license)

---

## 📋 Requirements

### Windows PC
- **OS & GPU:** Windows 10 or 11. Hardware encoding automatically selects **NVIDIA NVENC**, **AMD AMF**, **Intel Quick Sync (QSV)**, or **Windows Media Foundation**, falling back to software **x264/x265** if no hardware encoder is available.
- **Virtual Display Driver:** Recommended: [Virtual-Display-Driver](https://github.com/itsmikethetech/Virtual-Display-Driver) by MikeTheTech (IddCx).
  - *Note:* Unsigned drivers may require Test Mode (`bcdedit /set testsigning on`, then reboot).
- **ADB:** Android `platform-tools` (`adb.exe`) on `PATH`, or located in `ANDROID_HOME` / `ANDROID_SDK_ROOT` / `%LOCALAPPDATA%\Android\Sdk\platform-tools`.
- **Building from source (optional):** Visual Studio 2022+ (C++ desktop workload), CMake 3.24+, and FFmpeg via vcpkg:
  ```powershell
  vcpkg install "ffmpeg[nvcodec,amf,qsv,gpl,x264]:x64-windows"
  ```

### Android Tablet
- **OS:** Android 7.0+ (`minSdk 24`). **Android 11+ recommended** for MediaCodec low-latency mode.
- **USB Debugging:** Developer options and USB debugging enabled (accept the *"Allow USB debugging"* prompt for your PC).
- **Cable:** A data-capable USB cable (for USB mode or initial pairing).
- **Building from source (optional):** JDK 17 + Android SDK (API 35). A Gradle 8.9 wrapper (`android\gradlew.bat` / `android/gradlew`) is included—no global Gradle install needed.

---

## 🚀 Quick Start (Plug-and-Play)

See [Installation.md](Installation.md) for a step-by-step first-time setup walkthrough.

1. **Set up the virtual monitor:** Install the Virtual Display Driver, open **Settings → System → Display**, set **Multiple displays** to **Extend**, and snap the virtual monitor flush against one of your existing displays (no gap) so windows drag across smoothly.
2. **Download & extract:** Unzip `usb-display-bundle.zip` (from Releases or GitHub Actions) to a folder without spaces (e.g., `C:\usb-display`). It contains `usb-display.exe`, DLLs, `config.ini`, `launch.bat`, `scripts\`, and the Android APK.
3. **Launch & plug in:**
   - **Direct plug-and-play:** Double-click **`usb-display.exe`** (or **`launch.bat`**).
   - `usb-display.exe` automatically finds `config.ini` beside it, detects your plugged-in tablet over ADB (including hot-plugging later), creates and verifies `adb reverse`, auto-installs the APK if missing, pushes the pairing token, and launches the tablet app.
   - **Single-instance & clean exit:** Only one active instance runs at a time (re-launching restores the open window). Closing the window (`X`) stops streaming, releases port `27183`, cleans up the ADB reverse tunnel, and exits immediately.
4. **Move windows onto the tablet:** Drag windows across the extended edge or press **`Win + Shift + Left/Right`** to jump the active window onto the virtual display.

> [!NOTE]
> Dragging a browser tab onto the **USB Display Stream Control** window does not send it to the tablet—move windows onto the extended **Virtual Display Driver** monitor instead.

### `launch.bat` Arguments
`launch.bat` forwards all arguments to `scripts\install-and-run.ps1`:

| Option | Meaning |
| :--- | :--- |
| `-ApkPath <file>` | Specific APK to install (default: `app-release.apk` or `app-debug.apk` beside the script) |
| `-SkipApkInstall` | Skip installing/updating the APK |
| `-Serial <serial>` | Target a specific ADB device when multiple are connected |
| `-Port <port>` | Override `[net] port` from `config.ini` |
| `-HostAddress <ip>` | Launch the tablet app targeting a LAN IP instead of USB `127.0.0.1` |
| `-Config <file>` | Use a different config file |

---

## 🎛️ The Control Window

Starting `usb-display.exe` opens the native Win32 Host Control Window:

- **Display / Refresh / Display...:** Pick an attached monitor from the dropdown (or type a substring match), refresh the list, or click **Display...** to open Windows Display Settings directly.
- **Resolution (W × H) & Match Tablet Size:** Set a target resolution or check **Match Tablet Size** to automatically switch the virtual monitor to the closest driver-supported mode matching your tablet's native resolution, aspect ratio, and refresh rate.
- **Port / Bitrate / FPS / Codec / Encoder:** Edit stream parameters and choose an encoder backend (`auto`, `nvenc`, `amf`, `qsv`, `mf`, `software`).
- **Stream PC Audio / Allow LAN / Wi-Fi / Start with Windows (minimized to tray):** Toggle WASAPI loopback audio, enable encrypted LAN/Wi-Fi listening (`0.0.0.0`), or register `usb-display.exe --minimized` to start automatically in the tray at Windows sign-in.
- **Start Stream / Stop Stream / Apply & Save / Minimize to Tray:** Pause/resume streaming, apply settings live while saving `config.ini` (preserving comments and unrelated keys), or explicitly hide to the system tray. *(Clicking the normal window minimize button `_` keeps it on the taskbar; clicking `X` exits the app completely.)*
- **Run ADB Check / Launch Android Viewer / Copy Pairing Token:** Verify ADB + tunnel + token, force-relaunch the tablet app with the current port/token, or copy the 32-hex pairing token to your clipboard for LAN/Wi-Fi setup.
- **LAN Target, Live Telemetry & Rolling Activity Log:** Displays your PC's LAN IPv4 address(es), active encoder backend, live FPS, bitrate, RTT, dropped frames, and a scrollable rolling Activity Log showing `[net]`, `[auth]`, `[display]`, `[encoder]`, and `[adb]` diagnostics in real time.

---

## 🛠️ Building from Source

```powershell
# 1. Build PC streamer & run C++ tests (requires Visual Studio 2022+, CMake 3.24+, vcpkg)
cmake -S pc -B pc/build -A x64 -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake
cmake --build pc/build --config Release
ctest --test-dir pc/build -C Release --output-on-failure

# 2. Run Android unit tests & build APKs (requires JDK 17 + Android SDK API 35; Gradle wrapper included)
.\android\gradlew.bat -p android testDebugUnitTest assembleDebug assembleRelease --no-daemon

# 3. Run
.\launch.bat
```

### CLI & Script Options
- **`usb-display.exe`:** `--list` (print monitors and exit), `--config <path>`, `--serial <serial>`, `--minimized` (start hidden in system tray).
- **`scripts\run.ps1`:** `-Serial`, `-Port`, `-HostAddress`, `-Executable <path>`, `-Config <path>`, `-ForceStopApp`, `-ViewerOnly`.
- **CI & Automated Releases (`.github/workflows/build.yml`):**
  - Builds and unit-tests both Android (`testDebugUnitTest`, `assembleDebug`, `assembleRelease`) and Windows (`Release` + `ctest`), syntax-checks all PowerShell scripts, and packages `usb-display-bundle.zip`.
  - Optionally signs `app-release.apk` when GitHub Actions secrets `KEYSTORE_BASE64`, `KEYSTORE_PASSWORD`, `KEY_ALIAS`, and `KEY_PASSWORD` are configured (gracefully falling back to unsigned release + `app-debug.apk` if unset).
  - Pushing a `v*` tag automatically publishes a GitHub Release with `usb-display-bundle.zip`.

---

## ⚙️ Configuration (`config.ini`)

> [!TIP]
> Most settings can be edited and applied live from the Host Control Window (**Apply & Save**). Unknown keys or sections in `config.ini` are reported with their line numbers.

| Section | Key | Default | Meaning |
| :--- | :--- | :--- | :--- |
| `[video]` | `width`, `height` | `1920`, `1200` | Target virtual monitor mode (falls back cleanly to active mode if unsupported) |
| | `fps` | `60` | Stream/encode frame rate (`1–240`) |
| | `bitrate_kbps` | `20000` | Constant bitrate ceiling (`100–200000`; adapts down on congestion and recovers automatically) |
| | `codec` | `h264` | `h264` or `hevc` (auto-falls back if tablet only supports the alternate codec) |
| | `encoder` | `auto` | `auto`, `nvenc`, `amf`, `qsv`, `mf`, or `software` (`x264`/`x265`) |
| `[display]` | `monitor_match` | `Virtual Display Driver` | Substring of the monitor's device string or GDI name (`display_name` also accepted) |
| | `apply_mode` | `true` | Try to apply target mode to the virtual monitor on startup |
| | `match_tablet_mode` | `false` | Automatically match the virtual monitor to the tablet's reported resolution/aspect/Hz |
| | `display_hz` | `60` | Minimum refresh rate applied to the virtual monitor (`24–360`) |
| `[net]` | `port` | `27183` | TCP port (loopback via `adb reverse`, or LAN when `bind_address` is set) |
| | `bind_address` | `127.0.0.1` | Bind IP (`127.0.0.1` for USB-only, or `0.0.0.0` for LAN/Wi-Fi; enforces token + AES-GCM) |
| | `token_required` | `true` | Require the 16-byte pairing token on `HELLO` (always forced when `bind_address != 127.0.0.1`) |
| | `auto_launch_viewer` | `true` | Automatically set up ADB reverse, install missing APK, and launch/pair the tablet viewer |
| `[input]` | `enabled` | `true` | Inject touch, pen, mouse, and keyboard events into Windows |
| `[audio]` | `enabled` | `true` | Stream Windows desktop audio via WASAPI loopback (PCM16) |

---

## 📱 Using the Tablet App

- **Stats Overlay:** Press **Volume Up/Down** to toggle telemetry (resolution, codec, FPS, Mbps, decode ms, RTT). While disconnected or rejected, the overlay displays the exact server reject code (`ERR_BAD_TOKEN`, `ERR_CODEC_MISMATCH`, `ERR_DISPLAY_INIT`, `ERR_SERVER_STOPPED`, `ERR_PROTOCOL_VERSION`).
- **Top-Left HUD Pill:** Shows live streaming status or reject reason with quick toggles for **Touch/Stylus ON/OFF** and **Reconnect**. Collapses to a colored status dot after 4 seconds.
- **Bottom-Right USB Button (Control Drawer):**
  - **Mode:** Cycle **Touch**, **Trackpad** (with double-tap-and-drag + two-finger scroll), and **Stylus** (palm rejection + pressure/tilt).
  - **Audio:** Toggle tablet playback mute.
  - **Rotate:** Cycle **Landscape**, **Auto**, and **Portrait**.
  - **Host:** Edit target IP (`127.0.0.1` for USB or PC LAN IP), port, and 32-hex pairing token, or tap **Reset to USB**.
  - **Keyboard & Shortcut Keys:** Toggle on-screen keyboard, toggle telemetry, or tap `Esc`, `Tab`, `Ctrl`, `Alt`, `Win`, `Del`, and arrows (`Ctrl`/`Alt`/`Win` latch with blue highlight). Physical/Bluetooth keyboards also forward automatically without opening the soft keyboard.
  - **Connect / Disconnect**

---

## 🔒 Security & LAN Encryption

- **Pairing Token Authentication:** A cryptographically random 16-byte token (32 hex chars) is stored per Windows user at `%LOCALAPPDATA%\usb-display\token`.
  - Over **USB**, `usb-display.exe` and the launch scripts automatically push the token to the tablet via ADB intent extras (`--es token`) and self-heal if the token ever goes out of sync.
  - Over **LAN / Wi-Fi**, click **Copy Pairing Token** in the Host Control Window and paste it into the tablet's **Host** dialog (or run `.\scripts\run.ps1 -ViewerOnly -HostAddress <PC_LAN_IP>` once while plugged in over USB).
  - Rotating the token: delete `%LOCALAPPDATA%\usb-display\token` and relaunch—USB auto-re-pairs on the next connection.
- **LAN Transport Encryption (AES-128-GCM):** Non-loopback connections automatically negotiate `CRYPTO_INIT (0x09)` with a fresh per-session 12-byte random salt (`session_key = SHA256(token || salt)[0..15]`) and wrap all video, audio, cursor, and input frames in authenticated `ENC_FRAME (0x08)` envelopes with monotonic directional nonces. USB loopback (`127.0.0.1`) skips encryption to keep CPU overhead minimal.

---

## 🔧 Troubleshooting

| Symptom | Likely Cause / Fix |
| :--- | :--- |
| Tablet shows `Rejected: ERR_BAD_TOKEN` | Token mismatch or missing token. Over USB, `usb-display.exe` auto-pushes the fresh token within a few seconds; over LAN, use **Copy Pairing Token** in the Host UI and paste it into the tablet's **Host** dialog. |
| Tablet shows `Rejected: ERR_DISPLAY_INIT` | Check the Host **Activity Log**—usually the virtual monitor isn't attached/extended yet, or capture/encoder failed to initialize. |
| Tablet shows `Rejected: ERR_CODEC_MISMATCH` | Tablet lacks a decoder for the configured codec and fallback failed—switch `[video] codec` to `h264`. |
| Can't drag windows onto the tablet | Click **Display...** in the Host UI (Windows Settings → System → Display) and make sure the Virtual Display box snaps flush against another monitor with no gap. Or press **`Win + Shift + Right/Left`**. |
| Desktop shows, but Netflix/Disney+ video is black | Windows DRM/HDCP blacks out protected video during Desktop Duplication. Disable browser hardware acceleration for DRM sites or test with YouTube/Notepad. |
| `adb install` fails with `INSTALL_FAILED_UPDATE_INCOMPATIBLE` | Switching between debug and release-signed APKs: run `adb uninstall com.obinyxlabs.usbdisplay` once, then relaunch. |
| `adb not found` / `unauthorized` / `offline` | Install Android `platform-tools`, check your USB cable, accept the tablet's USB debugging prompt, or replug. |
| Low FPS on a static desktop | Expected—Desktop Duplication only produces new frames when pixels change on the virtual monitor. |

---

## 📂 Repository Layout

```text
docs/protocol.md              # Wire protocol spec (HELLO, CONFIG, REJECT, CRYPTO_INIT, ENC_FRAME, VIDEO, AUDIO, input)
config.ini                    # PC-side streamer settings
Installation.md               # Step-by-step installation and first-time setup guide
launch.bat                    # Double-click quick start (calls scripts/install-and-run.ps1)
scripts/
  common.ps1                  # Shared helpers (INI, ADB tunnel hygiene, stale-process cleanup, token, app launcher)
  adb_check.ps1               # Resets/verifies ADB reverse tunnel, viewer install, and token readiness
  run.ps1                     # Launches viewer and starts streamer (also supports -ViewerOnly and -HostAddress)
  install-and-run.ps1         # Optional APK install + tunnel + viewer + streamer launch
pc/
  src/                        # Windows C++17 host streamer
    main.cpp                  # Entry point, single-instance mutex, capture/encode/adaptive-bitrate loop, ADB auto-pair thread
    adb.*                     # Device state, verified reverse tunnel, APK install, viewer auto-launch, shutdown cancel
    auth.*                    # Pairing token I/O (BOM-safe), masking, constant-time compare, Windows CNG AES-128-GCM
    capture.*                 # DXGI Desktop Duplication + GDI initial baseline capture
    display_manager.*         # Monitor enumeration, exact/best-fit mode switching, monitor-gap detection
    encoder.*                 # D3D11 Video Processor (BT.709 NV12) + multi-backend FFmpeg encoder + live bitrate update
    server.*                  # Single-client TCP server, REJECT codes, codec fallback, AES-GCM framing, logging
    audio.*                   # WASAPI loopback PCM16 audio capture
    input.*                   # Native PT_TOUCH / PT_PEN / mouse / keyboard injection
    config.* / stream_control.* # Config validation, INI round-trip, thread-safe HostControlState & rolling log
    gui_win32.*               # HiDPI Win32 Host Control Window, tray icon, startup toggle, clipboard & LAN info
  tests/                      # CTest unit tests (config validation, auth/BOM, REJECT, AES-GCM, server lifecycle)
android/
  gradlew / gradlew.bat       # Checked-in Gradle 8.9 wrapper
  app/proguard-rules.pro      # R8/ProGuard keep rules for protocol, MediaCodec, and release error logging
  app/src/main/               # Kotlin Android viewer (MainActivity, Connection, Protocol, VideoDecoder, AudioPlayer, InputSender)
  app/src/test/               # JUnit tests (ProtocolTest)
```

---

## 🧠 Design Notes & Limitations

- **Low Latency:** Zero B-frames, no lookahead, infinite GOP with on-demand IDR keyframes, bounded 2-frame video queue, and GPU-resident BGRA→NV12 conversion.
- **Resilient Reconnects:** Hot-plugging USB automatically restores the reverse tunnel and relaunches/pairs the tablet app; live Windows monitor rearrangements update touch/cursor coordinates automatically without restarting.
- **Known Limitations:** Single client at a time; no HDR yet; DRM/HDCP-protected streams are blacked out by Windows Desktop Duplication.

---

### 🐼 About Obinyx Labs

This project is developed and maintained by **[Obinyx Labs](https://obinyxlabs.com)** — an independent solo studio building purposeful automation tools, security utilities, and interactive software.

*Engineered with a purpose.*

* 🌐 **Website:** [obinyxlabs.com](https://obinyxlabs.com)
* 📫 **Contact:** [contact@obinyxlabs.com](mailto:contact@obinyxlabs.com)

---

## 📄 License

See [`License.md`](License.md). If you distribute builds, note that they bundle FFmpeg libraries, which carry their own license terms.
