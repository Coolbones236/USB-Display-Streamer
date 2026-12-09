# USB Extended Display (Windows PC → Android tablet)

Wired, low-latency extended display. A Windows PC exposes a virtual monitor, captures it with
DXGI Desktop Duplication, encodes it with NVENC, and streams it through an `adb reverse` TCP tunnel
to an Android tablet that decodes with MediaCodec. Touch and stylus events travel back and are
injected on Windows.

> **Status: untested scaffold.** Nothing here has been compiled or run yet. Expect to fix build
> errors and tune settings on real hardware. Hot spots are marked with `TODO(verify)`.

```
usb-display/
  docs/protocol.md        wire format shared by both sides (read this first)
  config.ini              PC-side settings (resolution, fps, bitrate, monitor match, ...)
  scripts/adb_check.ps1   verifies adb + device + reverse tunnel
  scripts/run.ps1         checks adb, opens the tablet app, and runs the PC streamer
  scripts/install-and-run.ps1  installs an optional APK and starts the tablet app and streamer
  launch.bat              double-clickable Windows quick start
  pc/                     Windows C++ streamer (CMake, FFmpeg, D3D11/DXGI)
  android/                Kotlin viewer (MediaCodec, SurfaceView)
```

## Prerequisites

**Windows PC**
- Visual Studio 2022 (C++ desktop workload), CMake 3.24+
- FFmpeg dev libraries with NVENC support (vcpkg: `vcpkg install ffmpeg[nvcodec]:x64-windows`)
- Android platform-tools (`adb` on PATH)
- A virtual display driver. Recommended: **MikeTheTech Virtual-Display-Driver** (IddCx, signed builds
  available). Install it, then add a mode matching `config.ini` (e.g. 1920x1200 @ 60).
  Alternative: IddSampleDriver. Test Mode may be required for unsigned drivers
  (`bcdedit /set testsigning on`, reboot).

**Android tablet**
- USB debugging enabled, authorize this PC when prompted.
- Android Studio (or Gradle) to build the app; minSdk 24.

## Quick start

1. Install the virtual display driver; in Windows Display Settings extend the desktop onto it and
   place it where you like. To show a browser on the tablet, move its window onto this Windows
   virtual monitor (for example with `Win+Shift+Left/Right`); dragging a tab over the Android app
   does not move it to the virtual monitor.
2. Edit `config.ini`. Set `monitor_match` to part of the virtual monitor's device string.
   Run `usb-display.exe --list` to print monitors.
3. For a packaged Windows release, double-click `launch.bat`. It checks the virtual monitor and
   Android device, opens the tablet app, and starts the streamer. Put `app-debug.apk` beside
   `launch.bat` to have it installed automatically, or run
   `.\scripts\install-and-run.ps1 -ApkPath <path-to-app-debug.apk>`. Use
   `-Serial <device-serial>` if multiple Android devices are connected, `-Port <port>` to override
   the configured port, or `-SkipApkInstall` to skip automatic APK installation. The reverse
   tunnel is removed when the streamer exits.
4. When building from source instead, build the PC service:
   `cmake -S pc -B pc/build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake && cmake --build pc/build --config Release`,
   then build/install the Android app (`gradle -p android installDebug`) and run `scripts\run.ps1`.
   It opens the installed tablet app with the configured port and starts the PC streamer; pass
   `-Serial <device-serial>` if multiple Android devices are connected. Use `-Executable <path>` or
   `-Config <path>` to select the streamer build/config. Pass `-ForceStopApp` to also stop the
   tablet app when the streamer exits.
   Starting `usb-display.exe` opens its native host control window. The stream starts as before;
   use the window to stop/start streaming, save settings (which take effect after restart), check
   ADB, or launch the Android viewer without starting a second streamer.
5. Press a volume key on the tablet to toggle the stats overlay (fps, decode time, RTT, bitrate).
   It is always shown while disconnected, with the reason. The PC console prints a matching
   status line once per second (fps, Mbps, encode ms, RTT, dropped frames).

> The Android folder has no Gradle wrapper. Open `android/` in Android Studio (it generates one),
> or run `gradle -p android wrapper` once if you have Gradle installed.

## Definition of Done mapping

| MVP item | Where |
|---|---|
| Virtual display at chosen mode | `pc/src/display_manager.cpp` (mode set + detection) |
| Tablet shows desktop over USB | `capture.cpp` → `encoder.cpp` → `server.cpp` → `VideoDecoder.kt` |
| Clean reconnect | `server.cpp` accept loop, `Connection.kt` retry loop, `adb.cpp` re-establishes reverse |
| Accurate touch mapping | normalized coords in `InputSender.kt`, mapped in `input.cpp` |

## Known gaps / next steps

- Settings UI is a config file plus overlay readout (no GUI yet); `config.ini` changes need a restart.
- No audio, no Wi-Fi, no HDR, no palm rejection tuning.
- Encoder uses D3D11 hardware frames with BGRA input to match the Desktop Duplication texture format.
