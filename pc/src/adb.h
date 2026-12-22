#pragma once
#include <string>

namespace adb {
constexpr const char* kDefaultAppId = "com.obinyxlabs.usbdisplay";

enum class State { NoAdb, NoDevice, Unauthorized, Offline, Ambiguous, Ready };
const char* describe(State s);

// Queries `adb devices`; an empty requested serial is accepted only with one device.
State deviceState(const std::string& requestedSerial, std::string& activeSerial);

// Ensures `adb -s <serial> reverse tcp:<port> tcp:<port>` is active and verified via `--list`.
bool ensureReverse(int port, const std::string& serial);

// Removes the reverse tunnel for `port` on `serial` (best-effort cleanup).
bool removeReverse(int port, const std::string& serial);

// Checks whether the Android viewer package is installed on `serial`.
bool isAppInstalled(const std::string& serial, const std::string& appId = kDefaultAppId);

// Installs an APK onto `serial` with `-r -d`.
bool installApk(const std::string& serial, const std::string& apkPath, std::string& out);

// Force-stops (optional) and starts the Android viewer with port, host, and pairing token extras.
bool launchViewer(const std::string& serial, int port, const std::string& host,
                  const std::string& tokenHex, std::string& out,
                  const std::string& appId = kDefaultAppId, bool forceRestart = true);

// Signals any in-flight ADB command to terminate promptly during application shutdown.
void cancelPending();
}  // namespace adb
