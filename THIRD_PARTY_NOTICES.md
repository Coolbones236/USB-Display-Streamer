# Third-Party Notices

USB Display Streamer uses or interacts with the following third-party open-source components. Each component remains governed by its own license terms.

## FFmpeg
- **Website:** https://ffmpeg.org/
- **License:** GNU General Public License (GPL) v2 or later (when built with `--enable-gpl` / `libx264`), and GNU Lesser General Public License (LGPL) v2.1 or later for LGPL components.
- **Usage:** Video encoding libraries (`avcodec`, `avutil`, etc.) linked dynamically and bundled with Windows releases of `usb-display.exe`.

## x264
- **Website:** https://www.videolan.org/developers/x264.html
- **License:** GNU General Public License (GPL) v2 or later.
- **Usage:** Software H.264 fallback encoder included via vcpkg `ffmpeg[gpl,x264]`.

## nv-codec-headers / AMF / Intel VPL (via FFmpeg)
- **License:** MIT / BSD-style permissive licenses (see respective upstream repositories).
- **Usage:** Hardware encoder headers compiled into the FFmpeg build used by `usb-display.exe`.

## Virtual Display Driver (Recommended External Dependency — Not Bundled)
- **Website:** https://github.com/itsmikethetech/Virtual-Display-Driver
- **Usage:** Installed separately by the user to provide a virtual extended monitor on Windows.

## Android SDK Platform-Tools / ADB (External Dependency — Not Bundled)
- **Website:** https://developer.android.com/tools/releases/platform-tools
- **License:** Apache License 2.0.
- **Usage:** Invoked on the host to set up `adb reverse` tunnels and launch/install the Android viewer over USB.

## JUnit 4 (Build/Test Dependency Only — Not Bundled in APKs)
- **Website:** https://junit.org/junit4/
- **License:** Eclipse Public License 1.0.
- **Usage:** Unit tests for the Android wire protocol and AES-128-GCM helpers (`android/app/src/test`).
