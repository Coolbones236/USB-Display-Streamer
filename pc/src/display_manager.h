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
}  // namespace display
