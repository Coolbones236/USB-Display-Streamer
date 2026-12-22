# Changelog

All notable changes to **USB Display Streamer** are documented in this file.

## [1.0.0] — 2026-12-22

First official plug-and-play release of **USB Display Streamer** (Windows Host `1.0.0` + Android Viewer `1.0.0`, `versionCode 3`).

### Added
- **Plug-and-play USB auto-connect:** Double-clicking `usb-display.exe` (or `launch.bat`) automatically detects connected Android tablets over ADB (including hot-plugging), establishes and verifies `adb reverse`, auto-installs a bundled APK if missing, pushes the per-user pairing token, opens the tablet app, and self-heals token mismatches over USB.
- **Single-instance & clean exit:** OS-level named mutex guarantees only one active Windows host at a time (re-launching focuses the open window). Closing the window (`X`) or console immediately releases the TCP port, cancels in-flight ADB calls, cleans up the reverse tunnel, and exits cleanly.
- **AES-128-GCM LAN encryption:** Optional Wi-Fi/LAN streaming (`bind_address = 0.0.0.0`) automatically negotiates `CRYPTO_INIT (0x09)` with a per-session random salt (`SHA256(token || salt)[0..15]`) and wraps all video, audio, cursor, and input frames in authenticated `ENC_FRAME (0x08)` frames using Windows CNG (`bcrypt.h`) and Android `javax.crypto`.
- **Structured handshake rejection codes (`REJECT 0x07`):** Server sends explicit reason codes (`ERR_BAD_TOKEN`, `ERR_CODEC_MISMATCH`, `ERR_PROTOCOL_VERSION`, `ERR_DISPLAY_INIT`, `ERR_SERVER_STOPPED`) before closing; Android displays them immediately on the overlay and HUD pill and logs them via `Log.w`/`Log.e`.
- **Display intelligence & instant first frame:**
  - Optional **Match Tablet Size** (`[display] match_tablet_mode`) automatically applies the closest Virtual Display mode matching the tablet's native resolution, aspect ratio, and refresh rate.
  - Instant GDI baseline capture when connecting to an idle virtual monitor so the desktop/wallpaper renders immediately.
  - Live monitor-reposition tracking (no restart needed after rearranging displays in Windows Display Settings) plus automatic gap detection warnings and a **Display...** shortcut button.
- **Multi-backend encoding & adaptive bitrate:** Automatic backend selection (**NVENC → AMF → QSV → Media Foundation → x264/x265**), automatic codec fallback (`hevc` ↔ `h264`) during `HELLO`, and congestion-aware adaptive bitrate step-down/recovery.
- **Host Control Window upgrades:** Rolling auto-scrolling Activity Log showing `[net]`/`[auth]`/`[display]`/`[encoder]`/`[adb]` events, **LAN Target** IPv4 readout, **Copy Pairing Token** clipboard button, **Start with Windows (minimized to tray)** (`--minimized`), custom drawn window/tray icon, and `--version` CLI flag.
- **Android Viewer upgrades:** **Rotate: Landscape / Auto / Portrait** toggle, physical/Bluetooth hardware keyboard forwarding, manual 32-hex pairing token field in the Host dialog, atomic `SharedPreferences` persistence (`.commit()`), `singleTask` + `maxRecents="1"` single-instance behavior, `proguard-rules.pro` keep rules, checked-in Gradle 8.9 wrapper, and JUnit `ProtocolTest` suite.
- **Release CI & packaging:** All-in-one `usb-display-bundle.zip` artifact, optional secret-driven release APK signing (`KEYSTORE_BASE64`, `KEYSTORE_PASSWORD`, `KEY_ALIAS`, `KEY_PASSWORD`), `SHA256SUMS.txt`, and automated GitHub Releases on `v*` tags.

### Fixed
- Eliminated silent `"PC closed connection"` drops by waiting briefly for display/capture/encoder startup, removing Windows `SO_REUSEADDR` port hijacking, terminating stale `usb-display.exe` processes in launch scripts, resetting/verifying ADB reverse tunnels, and restoring `streamReady` after live network-only rebinds.
- Fixed UTF-8/UTF-16 BOM mismatches between PowerShell and C++ when reading `%LOCALAPPDATA%\usb-display\token`.
- Fixed color accuracy (BT.709 limited-range NV12 via D3D11 Video Processor), monochrome/XOR cursor rendering, and touch/stylus palm rejection.

## [0.1.0] — 2026-12-20

- Initial alpha release with DXGI capture, NVENC encoding, ADB USB reverse tunnel, WASAPI audio, Win32 control window, and Android MediaCodec viewer.
