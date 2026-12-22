# Copilot & Agent Instructions

## Architecture
- **Windows Host (`pc/`):** `usb-display.exe` (C++17, Win32, CMake) captures an attached virtual/extended monitor via **DXGI Desktop Duplication** (`capture.*`) with a GDI `BitBlt` baseline fallback when idle, converts full-range BGRA → BT.709 limited-range NV12 on the GPU using the **D3D11 Video Processor** (`encoder.*`), encodes via FFmpeg with automatic backend fallback (**NVENC → AMF → QSV → Media Foundation → libx264/libx265**) and adaptive bitrate, captures desktop audio via **WASAPI loopback** (`audio.*`), and serves a single TCP client (`server.*`, default `127.0.0.1:27183`).
- **Android Viewer (`android/`):** Pure Kotlin Android app (`com.obinyxlabs.usbdisplay`, `minSdk 24`, `targetSdk 35`, no third-party runtime dependencies) rendering via low-latency **MediaCodec** to a `SurfaceView` (`VideoDecoder.kt`), playing PCM16 audio via `AudioTrack` (`AudioPlayer.kt`), and forwarding touch/stylus/trackpad/mouse/keyboard input (`InputSender.kt`, `MainActivity.kt`). Primary test tablet: Lenovo Idea Tab (`TB336FU` / `HA2G22RR`, `2560x1600@90Hz`).
- **Wire Protocol (`docs/protocol.md`, `pc/src/protocol.h`, `Protocol.kt`):** Keep all three strictly in sync. Includes `HELLO (0x01)`, `CONFIG (0x02)`, `VIDEO (0x03)`, `PING/PONG (0x04/0x05)`, `REQ_IDR (0x06)`, structured `REJECT (0x07)` (`ERR_BAD_TOKEN`, `ERR_CODEC_MISMATCH`, `ERR_PROTOCOL_VERSION`, `ERR_DISPLAY_INIT`, `ERR_SERVER_STOPPED`), and optional LAN **AES-128-GCM** framing (`CRYPTO_INIT (0x09)` + `ENC_FRAME (0x08)` via Windows CNG `bcrypt.h` and Android `javax.crypto`).

## Threading, Lifecycle & Single-Instance Rules
- Win32 GUI (`gui_win32.cpp`) and Android Main/UI threads must **never** block on DXGI capture, FFmpeg encoding, ADB child processes, socket I/O, or `MediaCodec` operations. Marshal UI updates through `HostControlState` (including its rolling log queue) on Windows and `Handler`/`ExecutorService` on Android.
- `usb-display.exe` enforces a single active instance via the OS named mutex `Local\ObinyxLabs.UsbDisplayStreamer.SingleInstance` (re-launching restores the existing window) and must release port `27183`, cancel pending ADB child processes (`adb::cancelPending()`), and exit cleanly when the window (`WM_CLOSE`) or console closes. Do not hide to tray on standard `SIZE_MINIMIZED`—only on explicit **Minimize to Tray** or `--minimized`.
- Never set `SO_REUSEADDR` on the Windows listening socket (on Windows it permits dual-process port hijacking).

## Auth, Pairing & Launch Scripts
- Per-user 16-byte pairing token lives at `%LOCALAPPDATA%\usb-display\token` (32 lowercase hex chars; strip UTF-8 BOM and `\r`/`\n`/whitespace on both PC and Android; mask as first 4 hex chars + length in logs—never log the full token).
- Both `usb-display.exe`'s native `adbThread` (`pc/src/adb.cpp`) and the PowerShell scripts (`scripts/common.ps1`, `scripts/run.ps1`, `scripts/install-and-run.ps1`, `scripts/adb_check.ps1`) must keep intent extra keys (`port`, `host`, `token`) aligned with `MainActivity.kt`, verify `adb reverse --list`, and force-stop/restart cleanly when pushing a fresh token.
- Preserve existing `config.ini` keys, comments, and unrelated settings when updating configuration.

## Build, Tests & Release Hygiene
- **Windows:** CMake 3.24+ + MSVC + vcpkg FFmpeg (`ffmpeg[nvcodec,amf,qsv,gpl,x264]:x64-windows`). Run `ctest --test-dir pc/build -C Release --output-on-failure` (`config-validation-test` and `server-lifecycle-test`). Avoid adding external C++ dependencies when Windows platform APIs (`d3d11`, `dxgi`, `bcrypt`, `wasapi`, `win32`) suffice.
- **Android:** Use the checked-in Gradle 8.9 wrapper (`.\android\gradlew.bat -p android testDebugUnitTest assembleDebug assembleRelease --no-daemon`) with JDK 17. Keep `android/app/proguard-rules.pro` updated for any new protocol/model/MediaCodec classes and preserve `Log.i`/`Log.w`/`Log.e` in release builds.
- **CI (`.github/workflows/build.yml`):** Builds & tests Android + Windows, supports optional release APK signing via `KEYSTORE_BASE64`, `KEYSTORE_PASSWORD`, `KEY_ALIAS`, `KEY_PASSWORD` secrets, packages `usb-display-bundle.zip`, and publishes GitHub Releases on `v*` tags.
