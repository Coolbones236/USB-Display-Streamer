# Copilot instructions

- **Architecture:** `usb-display.exe` is the Windows C++ host. It captures the virtual/extended display (default `\\.\DISPLAY29`) with DXGI, converts frames via `swscale` to `AV_PIX_FMT_NV12`, encodes with NVENC (`h264` or `hevc`), and streams over TCP through ADB reverse (default port `27183`) to the Kotlin Android viewer, which renders with `MediaCodec` to a `SurfaceView`. The target tablet is a Lenovo Idea Tab (`HA2G22RR`).
- **Threading:** Win32 GUI and Android Main/UI threads must never block on DXGI capture, FFmpeg/NVENC encoding, socket I/O, or `MediaCodec` buffer operations. Keep such work on worker threads and marshal only UI updates to the UI thread.
- **Windows build:** Use CMake with MSVC and the existing FFmpeg/NVENC dependencies. Keep C++ at the project’s configured standard and avoid adding third-party dependencies without a clear need.
- **ADB workflow:** `scripts/adb_check.ps1` verifies ADB/device setup and the reverse tunnel; `scripts/run.ps1` prepares the Android viewer and runs the host. Preserve their existing behavior and parameters.
- **Configuration and scope:** Preserve existing `config.ini` keys and unrelated settings when updating configuration. Keep diffs focused, follow established patterns, and avoid changing capture, conversion, encoding, or rendering behavior unless the task requires it.
