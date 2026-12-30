<div align="center">

<img src="./assets/banner.svg" alt="Obinyx Labs — USB Display Streamer" width="100%" />

<br />

[![Studio](https://img.shields.io/badge/OBINYX%20LABS-STUDIO-744FC6?style=flat-square&labelColor=141115)](https://obinyxlabs.com)
[![CI](https://img.shields.io/github/actions/workflow/status/Coolbones236/USB-Display-Streamer/build.yml?branch=main&style=flat-square&label=CI%20%2F%20Build&labelColor=141115&color=4ADE80)](https://github.com/Coolbones236/USB-Display-Streamer/actions/workflows/build.yml)
![Release](https://img.shields.io/badge/Release-v1.0.0-4ADE80?style=flat-square&labelColor=141115)
![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20%E2%86%92%20Android%207.0%2B-25283D?style=flat-square&labelColor=141115)
![Encoders](https://img.shields.io/badge/Encoders-NVENC%20%7C%20AMF%20%7C%20QSV%20%7C%20MF%20%7C%20x264-8A68D8?style=flat-square&labelColor=141115)
![Security](https://img.shields.io/badge/Transport-USB%20ADB%20%7C%20AES--128--GCM%20LAN-744FC6?style=flat-square&labelColor=141115)
[![License](https://img.shields.io/badge/License-License.md-7D98A1?style=flat-square&labelColor=141115)](./License.md)

**Turn any Android tablet into a plug-and-play, low-latency extra monitor for Windows — built by [Obinyx Labs](https://obinyxlabs.com).**
<br />
*Hardware-accelerated virtual monitor streaming, WASAPI loopback desktop audio, native touch/stylus/trackpad/keyboard input, zero-setup USB auto-pairing, and AES-128-GCM encrypted LAN/Wi-Fi.*

[Why USB Display?](#-01--why-usb-display-streamer) •
[Quick Start](#-02--quick-start) •
[Architecture](#-03--streaming-architecture) •
[Controls](#-04--host--tablet-controls) •
[Config](#-05--configuration) •
[Security](#-06--security--lan-encryption) •
[Build & CI](#-07--building-from-source) •
[Troubleshooting](#-08--troubleshooting) •
[License](#-09--license--notices) •
[Obinyx Labs](#-about-obinyx-labs)

</div>

---

## ⚡ `01 //` Why USB Display Streamer?

Most secondary-display apps either require cloud accounts, choke on software encoding, drop stylus pressure, or silently drain tablet battery. **USB Display Streamer** is engineered from the ground up in native **C++17 (Win32 / D3D11)** and **Kotlin (Android MediaCodec)** with zero third-party runtime bloat:

| Engineering Pillar | How USB Display Streamer Delivers It |
| :--- | :--- |
| **True Plug-and-Play over USB** | Double-click `usb-display.exe` (or `launch.bat`) — it auto-detects plugged-in tablets over ADB, sets up and verifies `adb reverse`, auto-installs the APK if missing, pushes the pairing token, and self-heals on hot-plug. |
| **Hardware-First Low Latency** | Captures your virtual display via **DXGI Desktop Duplication** (with instant GDI baseline on idle screens), converts BGRA→NV12 (BT.709) on the GPU, and encodes via **NVENC / AMD AMF / Intel QSV / Media Foundation** (or `x264`/`x265` fallback) with zero B-frames and adaptive bitrate. |
| **Full Bi-Directional Input & Audio** | Streams Windows desktop audio via **WASAPI loopback (PCM16)** and injects **Touch**, **Trackpad**, **Stylus** (pressure, tilt, palm rejection), and **Physical/On-Screen Keyboard** natively into Windows (`PT_TOUCH` / `PT_PEN` / `SendInput`). |
| **Battery-Conscious Android Client** | Only holds `FLAG_KEEP_SCREEN_ON` while actively streaming, releases the audio DSP after 3 s of silence (plus PC-side silent-PCM filtering), throttles idle HUD redraws, and paces `MediaCodec` + `Surface.setFrameRate`. |
| **Encrypted LAN & Clean Lifecycle** | Supports **USB loopback** (`127.0.0.1`) or **AES-128-GCM encrypted LAN/Wi-Fi** (`0.0.0.0`) authenticated with a 16-byte pairing token. Enforces single-instance execution and cleanly releases port `27183` and ADB tunnels on exit. |

---

## 🚀 `02 //` Quick Start

> [!TIP]
> First time setting up a virtual monitor or ADB? Follow the step-by-step walkthrough in **[Installation.md](./Installation.md)**.

### 1. Set Up Your Virtual Monitor
Install the recommended [Virtual-Display-Driver](https://github.com/itsmikethetech/Virtual-Display-Driver) (IddCx), then open **Windows Settings → System → Display**:
- Set **Multiple displays** to **Extend**.
- Snap the virtual monitor **flush** against an existing monitor (no gap) so windows drag smoothly across the boundary.

### 2. Download & Extract
Unzip `usb-display-bundle.zip` (from [Releases](https://github.com/Coolbones236/USB-Display-Streamer/releases) or GitHub Actions) into a clean folder such as `C:\usb-display`. The bundle includes `usb-display.exe`, FFmpeg runtime DLLs, `config.ini`, `launch.bat`, `scripts\`, and the Android APK.

### 3. Plug In & Launch
1. Enable **USB Debugging** on your Android tablet and connect it with a data-capable USB cable (accept the *"Allow USB debugging"* prompt).
2. Double-click **`usb-display.exe`** (or **`launch.bat`**).
3. Move any window onto the tablet by dragging it across the extended edge or pressing **`Win + Shift + Left/Right`**.

> [!NOTE]
> Dragging a window onto the **USB Display Control Window** itself does not send it to the tablet — drag windows onto the extended **Virtual Display Driver** monitor instead.

<details>
<summary><strong>📋 Full Requirements &amp; <code>launch.bat</code> Arguments</strong> (click to expand)</summary>

#### Windows PC
- **OS:** Windows 10 or 11 (x64)
- **GPU / Encoder:** Auto-selects **NVIDIA NVENC**, **AMD AMF**, **Intel QSV**, or **Windows Media Foundation**, with automatic **x264/x265** software fallback
- **Virtual Display Driver:** [Virtual-Display-Driver](https://github.com/itsmikethetech/Virtual-Display-Driver) *(unsigned drivers may require Test Mode: `bcdedit /set testsigning on` + reboot)*
- **ADB:** Android `platform-tools` (`adb.exe`) on `PATH`, or in `ANDROID_HOME` / `ANDROID_SDK_ROOT` / `%LOCALAPPDATA%\Android\Sdk\platform-tools`

#### Android Tablet
- **OS:** Android 7.0+ (`minSdk 24`); **Android 11+ recommended** for `MediaCodec` low-latency mode
- **Cable:** Data-capable USB cable (for USB streaming or initial pairing)

#### `launch.bat` Options *(forwarded to `scripts\install-and-run.ps1`)*
| Flag | Description |
| :--- | :--- |
| `-ApkPath <file>` | Specific APK to install *(default: `app-release.apk` or `app-debug.apk` beside the script)* |
| `-Executable <file>` | Explicit path to `usb-display.exe` |
| `-SkipApkInstall` | Skip installing or updating the Android APK |
| `-Serial <serial>` | Target a specific ADB device when multiple Android devices are connected |
| `-Port <port>` | Override `[net] port` from `config.ini` |
| `-HostAddress <ip>` | Launch the tablet app targeting a LAN IP instead of USB `127.0.0.1` |
| `-Config <file>` | Use an alternate `config.ini` path |

</details>

---

## 🧩 `03 //` Streaming Architecture

```mermaid
flowchart LR
    subgraph PC["Windows PC Host (C++17 / Win32)"]
        VD["Virtual Display Driver\n(DXGI Desktop Duplication\n+ GDI Baseline)"]
        GPU["D3D11 Video Processor\n(BT.709 BGRA → NV12)"]
        ENC["Hardware / SW Encoder\n(NVENC • AMF • QSV • MF • x264)\n+ Adaptive Bitrate"]
        AUD["WASAPI Loopback\n(PCM16 + Silence Filter)"]
        INJ["Native Input Injector\n(PT_TOUCH • PT_PEN • SendInput)"]
        SRV["TCP Server + Auth\n(Single-Client • REJECT Codes)"]
    end

    subgraph Link["Transport Layer"]
        USB["USB ADB Reverse\n(127.0.0.1 — Zero Crypto Overhead)"]
        LAN["LAN / Wi-Fi\n(0.0.0.0 — AES-128-GCM Encrypted)"]
    end

    subgraph Tab["Android Tablet Viewer (Kotlin)"]
        NET["Connection & Crypto\n(HELLO • CRYPTO_INIT • ENC_FRAME)"]
        DEC["MediaCodec Decoder\n(Low-Latency Surface)"]
        PLY["AudioTrack Player\n(Idle DSP Release)"]
        UI["Touch / Trackpad / Stylus\n+ Hardware & Soft Keyboard"]
    end

    VD --> GPU --> ENC --> SRV
    AUD --> SRV
    SRV <--> USB <--> NET
    SRV <--> LAN <--> NET
    NET --> DEC
    NET --> PLY
    UI --> NET
    SRV --> INJ
```

- **Low-Latency Frame Pipeline:** Zero B-frames, no lookahead, infinite GOP with on-demand IDR keyframes, bounded 2-frame video queue, and GPU-resident BT.709 NV12 conversion.
- **Resilient Reconnects:** Hot-plugging USB automatically restores `adb reverse` and re-pairs the tablet; live Windows monitor rearrangements update touch and cursor coordinates without restarting the stream.
- **Known Limitations:** Single connected client at a time; no HDR yet; DRM/HDCP-protected streams (e.g., Netflix/Disney+ with hardware acceleration enabled) are blacked out by Windows Desktop Duplication.

---

## 💻 `04 //` Host & Tablet Controls

### Windows Host Control Window *(Obinyx Obsidian & Amethyst UI)*
- **Hero Telemetry Panel:** Live glowing status badge (`STREAMING` / `WAITING` / `STOPPED`), active encoder backend, transport mode (`USB Loopback` / `USB + LAN`), real-time **FPS • Mbps**, **RTT & dropped frames**, PC LAN IPv4 address(es), and primary **`▶ Start Stream`**, **`■ Stop Stream`**, and **`Apply & Save`** buttons.
- **`01 // DISPLAY & STREAM SETTINGS`:**
  - **Display / Refresh / Display...:** Pick any attached monitor, refresh the list, or jump straight to Windows Display Settings.
  - **Resolution & Match Tablet Size:** Manually choose `W × H` or auto-match the virtual monitor to the tablet's native resolution, aspect ratio, and refresh rate.
  - **Port / Bitrate / FPS / Codec / Encoder:** Live-editable stream parameters (`auto`, `nvenc`, `amf`, `qsv`, `mf`, `software`).
  - **Toggles:** **Stream PC Audio**, **Allow LAN / Wi-Fi**, **Start with Windows (in tray)**, and **Return apps to primary on stop** (automatically moves open, maximized, and minimized apps on the virtual display back to your primary monitor whenever you click **Stop Stream**, close/disconnect the tablet viewer, or close the desktop app).
- **Quick Utility Bar:** **Run ADB Check**, **Launch Android Viewer**, and **Copy Pairing Token**.
- **`02 // ACTIVITY LOG`:** Scrollable monospace diagnostics showing live `[net]`, `[auth]`, `[display]`, `[encoder]`, and `[adb]` events (with one-click **Clear**).
- **Window Lifecycle:** Only one instance runs at a time (re-launching focuses the open window). **`_`** minimizes to the taskbar, **Minimize to Tray** hides to the notification area, and **`X`** stops streaming, frees port `27183`, clears ADB tunnels, and exits cleanly.

### Android Tablet Viewer
- **Top-Left Status HUD:** Displays live resolution/FPS or exact server reject reason with one-tap **Touch ON/OFF** and **Reconnect**, auto-collapsing to a colored status dot after 4 seconds.
- **Telemetry Overlay (`Volume Up / Down`):** Toggles live resolution, codec, FPS, Mbps, decode time, and RTT. On disconnect/rejection, automatically shows the exact structured reject code (`ERR_BAD_TOKEN`, `ERR_CODEC_MISMATCH`, `ERR_DISPLAY_INIT`, `ERR_SERVER_STOPPED`, `ERR_PROTOCOL_VERSION`).
- **Draggable Bottom-Right `USB` Pill → Control Drawer:**
  - **Mode:** Cycle **Touch**, **Trackpad** *(double-tap-and-drag + two-finger scroll)*, and **Stylus** *(pressure, tilt, palm rejection)*.
  - **Audio / Rotate / Host:** Mute tablet audio, cycle **Landscape / Auto / Portrait**, or edit Host IP, port, and 32-hex pairing token (plus **Reset to USB**).
  - **Keyboard & Shortcut Bar:** Toggle soft keyboard, toggle telemetry, or tap `Esc`, `Tab`, `Ctrl`, `Alt`, `Win`, `Del`, and arrows (`Ctrl`/`Alt`/`Win` latch with an **Amethyst highlight**). Physical/Bluetooth keyboards forward directly without opening the soft keyboard.

---

## 🔧 `05 //` Configuration

> [!TIP]
> Most settings in `config.ini` can be changed live from the Host Control Window via **Apply & Save** (which preserves your comments and formatting). Unknown keys or sections are reported with exact line numbers.

| Section | Key | Default | Meaning |
| :--- | :--- | :---: | :--- |
| `[video]` | `width`, `height` | `1920`, `1200` | Target virtual monitor resolution *(cleanly adopts active mode if unsupported)* |
| | `fps` | `60` | Stream & encode frame rate (`1–240`) |
| | `bitrate_kbps` | `20000` | Constant bitrate ceiling (`100–200000`; adapts down on congestion and recovers) |
| | `codec` | `h264` | `h264` or `hevc` *(auto-falls back if tablet only supports the alternate codec)* |
| | `encoder` | `auto` | `auto`, `nvenc`, `amf`, `qsv`, `mf`, or `software` (`x264`/`x265`) |
| `[display]` | `monitor_match` | `Virtual Display Driver` | Substring of monitor device string or GDI name (`display_name` also accepted) |
| | `apply_mode` | `true` | Apply target resolution/refresh rate to the virtual monitor on startup |
| | `match_tablet_mode` | `false` | Auto-switch virtual monitor to match the tablet's native resolution, aspect & Hz |
| | `move_windows_on_stop` | `true` | Move apps from the virtual display back to the primary monitor on Stop Stream, tablet disconnect, or app exit |
| | `display_hz` | `60` | Minimum refresh rate applied to the virtual monitor (`24–360`) |
| `[net]` | `port` | `27183` | TCP port (USB loopback via `adb reverse`, or LAN when `bind_address` is set) |
| | `bind_address` | `127.0.0.1` | `127.0.0.1` for USB-only, or `0.0.0.0` for LAN/Wi-Fi *(enforces token + AES-GCM)* |
| | `token_required` | `true` | Require 16-byte pairing token on `HELLO` *(always forced for non-loopback)* |
| | `auto_launch_viewer` | `true` | Auto-configure `adb reverse`, install missing APK, and launch/pair tablet viewer |
| `[input]` | `enabled` | `true` | Inject touch, stylus, mouse, and keyboard input into Windows |
| `[audio]` | `enabled` | `true` | Stream Windows desktop audio via WASAPI loopback (PCM16) |

---

## 🔒 `06 //` Security & LAN Encryption

- **Cryptographic Pairing Token:** A random 16-byte token (32 hex chars) is generated per Windows user at `%LOCALAPPDATA%\usb-display\token` (UTF-8/BOM/whitespace safe, auto-regenerated if corrupted).
  - **USB Mode:** Automatically pushed via ADB intent extras (`--es token`) and self-healed on token mismatch.
  - **LAN / Wi-Fi Mode:** Click **Copy Pairing Token** in the Host Control Window and paste it into the tablet's **Host** dialog — or run `.\scripts\run.ps1 -ViewerOnly -HostAddress <PC_LAN_IP>` once while plugged in over USB.
  - **Token Rotation:** Delete `%LOCALAPPDATA%\usb-display\token` and relaunch; USB auto-re-pairs on the next connection.
- **Authenticated LAN Transport (`AES-128-GCM`):** Every non-loopback connection automatically negotiates `CRYPTO_INIT (0x09)` with a fresh per-session 12-byte random salt (`session_key = SHA256(token || salt)[0..15]`) and wraps all video, audio, cursor, and input packets in `ENC_FRAME (0x08)` envelopes using monotonic directional nonces. USB loopback (`127.0.0.1`) skips encryption to keep CPU overhead minimal.

---

## 📦 `07 //` Building from Source

### Prerequisites
- **Windows Host:** Visual Studio 2022+ (C++ desktop workload), CMake 3.24+, and FFmpeg via vcpkg:
  ```powershell
  vcpkg install "ffmpeg[nvcodec,amf,qsv,gpl,x264]:x64-windows"
  ```
- **Android Viewer:** JDK 17 + Android SDK (API 35). A Gradle 8.9 wrapper (`android\gradlew.bat` / `android/gradlew`) is included — no global Gradle install needed.

### Build, Test & Run
```powershell
# 1. Build Windows C++17 host streamer & run CTest suite
cmake -S pc -B pc/build -A x64 -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake
cmake --build pc/build --config Release
ctest --test-dir pc/build -C Release --output-on-failure

# 2. Run Android JUnit tests & build Debug + Release APKs
.\android\gradlew.bat -p android testDebugUnitTest assembleDebug assembleRelease --no-daemon

# 3. Launch plug-and-play
.\launch.bat
```

### CLI Flags & Automated CI Releases
- **`usb-display.exe`:** `--list` *(print attached monitors and exit)*, `--config <path>`, `--serial <serial>`, `--minimized` *(start hidden in system tray)*.
- **`scripts\run.ps1`:** `-Serial`, `-Port`, `-HostAddress`, `-Executable <path>`, `-Config <path>`, `-ForceStopApp`, `-ViewerOnly`.
- **GitHub Actions ([`.github/workflows/build.yml`](./.github/workflows/build.yml)):**
  - Builds and unit-tests both Android (`testDebugUnitTest`, `assembleDebug`, `assembleRelease`) and Windows (`Release` + `ctest`), syntax-checks all PowerShell scripts, and packages `usb-display-bundle.zip` with `SHA256SUMS.txt`.
  - Optionally signs `app-release.apk` when `KEYSTORE_BASE64`, `KEYSTORE_PASSWORD`, `KEY_ALIAS`, and `KEY_PASSWORD` secrets are configured (gracefully falling back to unsigned release + `app-debug.apk`).
  - Pushing a `v*` tag automatically publishes a GitHub Release with `usb-display-bundle.zip` and checksums.

<details>
<summary><strong>📂 Repository Structure</strong> (click to expand)</summary>

```text
USB Display Streamer/
├── .github/workflows/build.yml   # Windows + Android CI, signing & automated Release bundler
├── assets/banner.svg             # Obinyx Obsidian & Amethyst hero banner + UI preview
├── docs/protocol.md              # Wire protocol spec (HELLO, CONFIG, REJECT, CRYPTO_INIT, ENC_FRAME, VIDEO, AUDIO, input)
├── config.ini                    # PC-side streamer configuration
├── Installation.md               # Step-by-step first-time setup guide
├── CHANGELOG.md                  # Release history
├── launch.bat                    # Double-click plug-and-play launcher
├── scripts/
│   ├── common.ps1                # Shared helpers (INI, ADB tunnel hygiene, stale-process cleanup, token, launcher)
│   ├── adb_check.ps1             # Resets/verifies ADB reverse tunnel, APK install & token readiness
│   ├── run.ps1                   # Launches viewer & starts streamer (supports -ViewerOnly and -HostAddress)
│   └── install-and-run.ps1       # Optional APK install + tunnel + viewer + streamer launch
├── pc/
│   ├── src/
│   │   ├── main.cpp              # Single-instance mutex, capture/encode/adaptive-bitrate loop, ADB auto-pair thread
│   │   ├── gui_win32.*           # HiDPI Obinyx Obsidian & Amethyst Win32 Host Control Window, tray & startup toggle
│   │   ├── adb.*                 # Device detection, verified reverse tunnel, APK install & viewer auto-launch
│   │   ├── auth.*                # BOM-safe token I/O, masking, constant-time compare & Windows CNG AES-128-GCM
│   │   ├── capture.*             # DXGI Desktop Duplication + GDI initial baseline capture
│   │   ├── display_manager.*     # Monitor enumeration, exact/best-fit mode switching & monitor-gap detection
│   │   ├── encoder.*             # D3D11 Video Processor (BT.709 NV12) + multi-backend FFmpeg encoder
│   │   ├── server.*              # Single-client TCP server, REJECT codes, codec fallback & AES-GCM framing
│   │   ├── audio.*               # WASAPI loopback PCM16 capture + silence suppression
│   │   ├── input.*               # Native PT_TOUCH / PT_PEN / mouse / keyboard injection
│   │   └── config.* / stream_control.* # Config validation, INI round-trip & thread-safe telemetry/log state
│   └── tests/                    # CTest suite (config validation, auth/BOM, REJECT, AES-GCM, server lifecycle)
└── android/
    ├── gradlew / gradlew.bat     # Checked-in Gradle 8.9 wrapper
    ├── app/proguard-rules.pro    # R8/ProGuard keep rules for protocol, MediaCodec & release diagnostics
    ├── app/src/main/             # Kotlin viewer (MainActivity, Connection, Protocol, VideoDecoder, AudioPlayer, InputSender)
    └── app/src/test/             # JUnit tests (ProtocolTest)
```

</details>

---

## 🩺 `08 //` Troubleshooting

| Symptom | Cause & Fix |
| :--- | :--- |
| **`Rejected: ERR_BAD_TOKEN`** | Token mismatch or missing token. Over USB, `usb-display.exe` auto-pushes the fresh token within seconds; over LAN, click **Copy Pairing Token** in the Host UI and paste it into the tablet's **Host** dialog. |
| **`Rejected: ERR_DISPLAY_INIT`** | Check the Host **Activity Log** — usually the virtual monitor isn't attached/extended yet, or capture/encoder failed to initialize. |
| **`Rejected: ERR_CODEC_MISMATCH`** | Tablet lacks a decoder for the selected codec and fallback failed — switch `[video] codec` to `h264`. |
| **Can't drag windows onto the tablet** | Click **Display...** in the Host UI and ensure the Virtual Display box snaps flush against another monitor with no gap — or press **`Win + Shift + Right/Left`**. |
| **Black video on Netflix / Disney+** | Windows DRM/HDCP blanks protected video during Desktop Duplication. Disable browser hardware acceleration for DRM sites or test with YouTube/Notepad. |
| **`INSTALL_FAILED_UPDATE_INCOMPATIBLE`** | Switching between debug and release-signed APKs: run `adb uninstall com.obinyxlabs.usbdisplay` once, then relaunch. |
| **`adb not found` / `unauthorized` / `offline`** | Install Android `platform-tools`, check your USB cable, accept the tablet's USB debugging prompt, or replug. |
| **Low FPS on a static desktop** | Expected — Desktop Duplication only emits frames when pixels change on the virtual monitor. |

---

## 📜 `09 //` License & Notices

See **[`License.md`](./License.md)** for license terms and **[`THIRD_PARTY_NOTICES.md`](./THIRD_PARTY_NOTICES.md)** for bundled component attributions.

> [!IMPORTANT]
> Prebuilt Windows distributions bundle **FFmpeg** libraries (`avcodec`, `avutil`, `swscale`, etc.), which carry their own license obligations — review [`THIRD_PARTY_NOTICES.md`](./THIRD_PARTY_NOTICES.md) when redistributing binaries.

---

## 🐼 About Obinyx Labs

This project is developed and maintained by **[Obinyx Labs](https://obinyxlabs.com)** — an independent solo studio building purposeful automation tools, security utilities, and interactive software.

*Engineered with a purpose.*

* 🌐 **Website:** [obinyxlabs.com](https://obinyxlabs.com)
* 📫 **Contact:** [contact@obinyxlabs.com](mailto:contact@obinyxlabs.com)
