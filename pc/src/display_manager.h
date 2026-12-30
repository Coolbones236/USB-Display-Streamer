#pragma once
#include <string>
#include <vector>
#include <windows.h>

struct MonitorInfo {
  std::wstring gdiName;     // e.g. \\.\DISPLAY3 (matches DXGI_OUTPUT_DESC.DeviceName)
  std::wstring deviceString;  // driver-provided string, used for matching
  RECT rect{};              // position in virtual-screen coordinates
  int refreshHz = 60;       // active refresh rate from ENUM_CURRENT_SETTINGS
  bool attached = false;
  bool primary = false;
};

namespace display {
std::vector<MonitorInfo> list();

// Finds the first attached monitor whose device string contains `match` (case-insensitive).
bool find(const std::string& match, MonitorInfo& out);

// Tries to switch the monitor to width x height @ hz. Returns false if unsupported.
bool applyMode(const MonitorInfo& m, int width, int height, int hz);

// Tries exact (desiredW x desiredH @ desiredHz), then searches all driver-supported modes
// for the closest aspect-ratio / resolution match. Returns true if a mode was applied.
bool applyBestMode(const MonitorInfo& m, int desiredW, int desiredH, int desiredHz,
                   int& appliedW, int& appliedH, int& appliedHz);

// Checks whether `target` is separated by a gap from all other attached monitors.
bool hasMonitorGap(const MonitorInfo& target, std::string& warning);

// Moves visible (and minimized) application windows from `source` back to the primary monitor.
// Returns the number of windows moved. Does nothing and returns 0 if `source` is primary.
int moveWindowsToPrimary(const MonitorInfo& source);
}  // namespace display
