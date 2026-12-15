USB Display Streamer (Windows PC → Android tablet)

Use an Android tablet as a wired, low-latency extra monitor for a Windows PC.

A virtual monitor on the PC is captured with DXGI Desktop Duplication, converted and encoded on the GPU with NVENC (H.264 or HEVC), and sent over an adb reverse TCP tunnel to an Android app that decodes it with MediaCodec. Touch, stylus, mouse-style and keyboard input travel back over the same connection and are injected into Windows.

Status: early / work in progress. The core path (virtual monitor → NVENC → USB → tablet, with touch input) has been run on real hardware, but it has only been tried on one PC/tablet pairing and some code paths are still marked TODO(verify). Expect rough edges and please open an issue.

What you need

Windows PC

Windows 10 or 11 with an NVIDIA GPU that supports NVENC (the encoder is NVENC-only for now).
A virtual display driver. Recommended: Virtual-Display-Driver by MikeTheTech (IddCx). Add a mode that matches config.ini (for example 1920x1200 @ 60). Unsigned drivers may need Test Mode (bcdedit /set testsigning on, then reboot).
Android platform-tools (adb) on PATH, or in ANDROID_HOME / %LOCALAPPDATA%\Android\Sdk\platform-tools.
To build from source: Visual Studio 2022 or newer (C++ desktop workload), CMake 3.24+, and FFmpeg with NVENC via vcpkg: vcpkg install ffmpeg[nvcodec]:x64-windows.

Android tablet

Android 7.0+ (minSdk 24; Android 11+ recommended for MediaCodec low-latency mode).
Developer options and USB debugging enabled; accept the "Allow USB debugging" prompt for this PC.
A data-capable USB cable.
To build the app: Android Studio, or Gradle 8.9 with JDK 17.
Quick start (packaged Windows release)
Install the virtual display driver. In Settings → System → Display, set Multiple displays to Extend and position the virtual monitor where you like.
Extract the usb-display-windows release to a folder without spaces, for example C:\usb-display-windows. Put app-debug.apk next to launch.bat if you want it installed automatically.
Run usb-display.exe --list and copy part of your virtual monitor's device string into monitor_match in config.ini (the default is Virtual Display Driver).
Plug in the tablet and double-click launch.bat. It checks adb and the device, installs the APK if present, opens the app on the tablet with the right port and pairing token, and starts the streamer. The reverse tunnel is removed when the streamer exits.
Move a window onto the virtual monitor (for example Win+Shift+Left/Right) to see it on the tablet. Dragging a browser tab onto the Android app does not move it to the virtual monitor.

launch.bat forwards its arguments to scripts\install-and-run.ps1:

Option	Meaning
-ApkPath <file>	APK to install (default: app-debug.apk beside the script)
-SkipApkInstall	Do not install an APK
-Serial <serial>	Pick a device when several are connected
-Port <port>	Override the port from config.ini
-Config <file>	Use a different config file
The control window

Starting usb-display.exe opens a small host window:

Display name / Port / Bitrate / Frame rate / Codec: the main settings (see below).
Start Stream / Stop Stream: pause and resume streaming without quitting.
Save Config: writes the values back to config.ini, keeping your comments and other keys. Changes take effect after you restart usb-display.exe.
Run ADB Check: verifies adb, the device, and the reverse tunnel.
Launch Android Viewer: opens the tablet app (runs scripts\run.ps1 -ViewerOnly) without starting a second streamer.
The bottom of the window shows status, live fps and bitrate, and the output of the last script.

"Display name" is a substring match against the virtual monitor's device string, the same as monitor_match in config.ini.

Building from source
powershell
# PC streamer
cmake -S pc -B pc/build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build pc/build --config Release
ctest --test-dir pc/build -C Release --output-on-failure

# Android app (no Gradle wrapper is checked in: open android/ in Android Studio once,
# or run `gradle -p android wrapper`)
gradle -p android installDebug

# Run
.\scripts\run.ps1

scripts\run.ps1 opens the installed tablet app and starts the streamer. Options: -Serial, -Port (with -ViewerOnly), -Executable <path>, -Config <path>, -ForceStopApp (also stop the tablet app when the streamer exits), -ViewerOnly (just open the app, no streamer).

usb-display.exe itself accepts --list (print monitors and exit), --config <path> and --serial <serial>.

CI (.github/workflows/build.yml) builds the APK and the Windows release, runs the C++ tests, and syntax-checks the PowerShell scripts.

Configuration (config.ini)

Restart usb-display.exe after editing. Unknown keys and sections are rejected with the line number.

Section	Key	Default	Meaning
[video]	width, height	1920, 1200	Mode applied to the virtual monitor (must be a mode the driver offers)
	fps	60	Stream/encode frame rate (1–240). Never encodes more than this per second
	bitrate_kbps	20000	Constant bitrate target (100–200000)
	codec	h264	h264 or hevc; the tablet must have a matching decoder
[display]	monitor_match	Virtual Display Driver	Substring of the monitor's device string (display_name is accepted as an alias)
	apply_mode	true	Set width x height on the virtual monitor at startup
	display_hz	60	Refresh rate for the virtual monitor (24–360). The applied rate is max(display_hz, fps), so a 30 fps stream does not slow Windows itself to 30 Hz
[net]	port	27183	TCP port on 127.0.0.1 (and on the tablet through adb reverse)
	token_required	true	Require the pairing token (see Security). Leave on
[input]	enabled	true	Inject touch/pen/keyboard events from the tablet into Windows
Using the tablet app
Volume up/down toggles the stats overlay (fps, decode time, RTT, bitrate). It is always shown while disconnected, with the reason.
The top-left pill shows state and has Touch/stylus ON/OFF and Reconnect; it collapses to a dot after a few seconds.
The bottom-right USB button opens controls: input mode (Touch, Trackpad, Stylus), on-screen keyboard, telemetry, Esc/Tab/Ctrl/Alt/Win/Del and arrow keys (Ctrl/Alt/Win latch until pressed again), and Connect/Disconnect.
The PC console prints a status line once per second (fps, Mbps, encode ms, RTT, dropped frames). The fps shown is frames actually sent: Desktop Duplication only produces a frame when the screen changes, so a mostly static desktop reports less than the configured fps.
Security

The streamer listens only on 127.0.0.1, but any program on the PC could still connect to that port and, because the protocol carries keyboard and touch events, type into Windows. To prevent that, the tablet must present a pairing token in its first message:

The token is 16 random bytes stored as 32 hex digits in %LOCALAPPDATA%\usb-display\token (per Windows user). The streamer or the scripts create it on first use.
run.ps1 and install-and-run.ps1 pass it to the app as the token intent extra, and the app keeps a copy in its private storage, so opening the app by hand works afterwards.
If the app has never been launched through a script it has no token, keeps retrying, and the PC console prints rejected client: missing or wrong pairing token.
To rotate the token, delete the file and relaunch through a script.
token_required = false disables the check and the streamer prints a warning. Programs running as the same Windows user can read the token file, but they could already inject input as you.
Troubleshooting
Symptom	Likely cause / fix
[display] no attached monitor matching "..."	Run usb-display.exe --list, make sure the virtual monitor is extended (attached), and adjust monitor_match
[display] could not set WxH@Hz	The driver has no such mode; add it in the driver's settings or set apply_mode = false
adb not found / no device / unauthorized / offline	Install platform-tools, check the cable and USB debugging, accept the prompt on the tablet, or replug
multiple ADB devices	Pass -Serial <serial> (or --serial)
NVENC encoder not found in this FFmpeg build	Rebuild FFmpeg with ffmpeg[nvcodec] and use an NVIDIA GPU
client does not support configured codec	The tablet has no decoder for codec; switch to h264
App shows "Waiting for PC..." forever	Streamer not running, tunnel missing (Run ADB Check), or token mismatch (see Security)
[capture] lost, re-initializing	Expected on resolution change, UAC/secure desktop, or a GPU reset; it recovers by itself
Low fps on a quiet desktop	Normal: frames are only produced when the screen changes
Colours look slightly off	Video is BT.709 limited range; report the tablet model if it persists
Repository layout
docs/protocol.md              wire format shared by both sides (read this first)
config.ini                    PC-side settings
launch.bat                    double-click quick start (calls install-and-run.ps1)
scripts/adb_check.ps1         verifies adb, the device, and the reverse tunnel
scripts/run.ps1               opens the tablet app and runs the streamer
scripts/install-and-run.ps1   installs an optional APK, then does what run.ps1 does
scripts/common.ps1            shared helpers (ini reader, adb lookup, pairing token)
pc/src/                       Windows C++ streamer
  capture.*                   DXGI Desktop Duplication
  encoder.*                   D3D11 video processor (BGRA→NV12) + FFmpeg NVENC
  server.*                    TCP server, send queue, input/cursor messages
  adb.*                       device state + reverse tunnel (run on its own thread)
  auth.*                      pairing token
  display_manager.*           virtual monitor lookup and mode setting
  input.*                     touch/pen/mouse/keyboard injection
  config.* / stream_control.* config parsing and the GUI's save/validate logic
  gui_win32.*                 host control window
pc/tests/                     config and server tests (run by CTest)
android/                      Kotlin viewer (MediaCodec, SurfaceView)
Design notes
Latency: no B-frames, no lookahead, infinite GOP with on-demand keyframes. The send queue holds at most two video frames; if the socket backs up, stale frames are dropped and a keyframe is requested. Frames stay on the GPU from capture to NVENC.
Frame pacing: the newest captured image is encoded when the next slot at fps is due, so a 30 fps stream from a 60 Hz monitor shows the latest picture.
Reconnects: the streamer's accept loop, the app's 1 s retry loop, and the adb supervisor thread (which re-creates the reverse tunnel) make unplug/replug and restarts work.
Touch mapping: the app letterboxes the video and sends normalized coordinates; the PC maps them to the virtual monitor's rectangle.
Known limitations
NVIDIA/NVENC only; no AMD/Intel encoder fallback yet.
Single client, USB (adb) only: no Wi-Fi mode, no audio, no HDR.
Settings saved from the control window apply after a restart.
No palm-rejection tuning.
The Android package is still com.example.usbdisplay and only debug APKs are built.
License

See END USER LICENSE AGREEMENT (EULA).md. If you distribute builds, note that they bundle FFmpeg libraries, which carry their own license terms.
