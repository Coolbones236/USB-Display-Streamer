#include "display_manager.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <limits>

namespace display {

std::vector<MonitorInfo> list() {
  std::vector<MonitorInfo> v;
  DISPLAY_DEVICEW dd{sizeof dd};
  for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd = DISPLAY_DEVICEW{sizeof dd}) {
    MonitorInfo m;
    m.gdiName = dd.DeviceName;
    m.deviceString = dd.DeviceString;
    m.attached = (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0;
    m.primary = (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;
    if (m.attached) {
      DEVMODEW dm{};
      dm.dmSize = sizeof dm;
      if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
        m.rect = {dm.dmPosition.x, dm.dmPosition.y,
                  dm.dmPosition.x + (LONG)dm.dmPelsWidth,
                  dm.dmPosition.y + (LONG)dm.dmPelsHeight};
        m.refreshHz = dm.dmDisplayFrequency > 0 ? static_cast<int>(dm.dmDisplayFrequency) : 60;
      }
    }
    v.push_back(std::move(m));
  }
  return v;
}

static std::wstring lower(std::wstring s) {
  std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)std::towlower(c); });
  return s;
}

bool find(const std::string& match, MonitorInfo& out) {
  std::wstring needle = lower(std::wstring(match.begin(), match.end()));
  for (auto& m : list()) {
    if (!m.attached) continue;
    if (lower(m.gdiName).find(needle) != std::wstring::npos ||
        lower(m.deviceString).find(needle) != std::wstring::npos) { out = m; return true; }
  }
  return false;
}

bool applyMode(const MonitorInfo& m, int width, int height, int hz) {
  DEVMODEW current{};
  current.dmSize = sizeof current;
  if (!EnumDisplaySettingsW(m.gdiName.c_str(), ENUM_CURRENT_SETTINGS, &current)) return false;
  if ((int)current.dmPelsWidth == width && (int)current.dmPelsHeight == height &&
      (int)current.dmDisplayFrequency == hz)
    return true;  // already set

  auto tryApply = [&](int targetHz) -> bool {
    DEVMODEW dm = current;
    dm.dmPelsWidth = static_cast<DWORD>(width);
    dm.dmPelsHeight = static_cast<DWORD>(height);
    dm.dmDisplayFrequency = static_cast<DWORD>(targetHz);
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
    if (ChangeDisplaySettingsExW(m.gdiName.c_str(), &dm, nullptr, CDS_TEST, nullptr) !=
        DISP_CHANGE_SUCCESSFUL) {
      return false;
    }
    return ChangeDisplaySettingsExW(m.gdiName.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr) ==
           DISP_CHANGE_SUCCESSFUL;
  };

  if (tryApply(hz)) return true;
  // If the requested refresh rate isn't supported for this resolution, retry at the active Hz.
  if (current.dmDisplayFrequency > 0 && static_cast<int>(current.dmDisplayFrequency) != hz) {
    return tryApply(static_cast<int>(current.dmDisplayFrequency));
  }
  return false;
}

bool applyBestMode(const MonitorInfo& m, int desiredW, int desiredH, int desiredHz,
                   int& appliedW, int& appliedH, int& appliedHz) {
  appliedW = std::max(2, static_cast<int>(m.rect.right - m.rect.left));
  appliedH = std::max(2, static_cast<int>(m.rect.bottom - m.rect.top));
  appliedHz = m.refreshHz > 0 ? m.refreshHz : 60;
  if (desiredW <= 0 || desiredH <= 0) return false;
  if (desiredHz <= 0) desiredHz = 60;

  if (applyMode(m, desiredW, desiredH, desiredHz)) {
    DEVMODEW now{};
    now.dmSize = sizeof now;
    if (EnumDisplaySettingsW(m.gdiName.c_str(), ENUM_CURRENT_SETTINGS, &now)) {
      appliedW = static_cast<int>(now.dmPelsWidth);
      appliedH = static_cast<int>(now.dmPelsHeight);
      appliedHz = now.dmDisplayFrequency > 0 ? static_cast<int>(now.dmDisplayFrequency) : desiredHz;
    } else {
      appliedW = desiredW;
      appliedH = desiredH;
      appliedHz = desiredHz;
    }
    return true;
  }

  const double targetAspect = static_cast<double>(desiredW) / static_cast<double>(desiredH);
  double bestScore = (std::numeric_limits<double>::max)();
  int bestW = 0, bestH = 0, bestHz = 0;

  DEVMODEW mode{};
  mode.dmSize = sizeof mode;
  for (DWORD idx = 0; EnumDisplaySettingsW(m.gdiName.c_str(), idx, &mode); ++idx) {
    if (mode.dmBitsPerPel != 32 || mode.dmPelsWidth < 640 || mode.dmPelsHeight < 480) continue;
    if ((mode.dmPelsWidth & 1) || (mode.dmPelsHeight & 1)) continue;
    const int mw = static_cast<int>(mode.dmPelsWidth);
    const int mh = static_cast<int>(mode.dmPelsHeight);
    const int mhz = mode.dmDisplayFrequency > 0 ? static_cast<int>(mode.dmDisplayFrequency) : 60;
    const double aspect = static_cast<double>(mw) / static_cast<double>(mh);
    const double aspectErr = std::abs(aspect - targetAspect);
    const double sizeErr =
        std::abs(static_cast<double>(mw - desiredW)) / static_cast<double>(desiredW) +
        std::abs(static_cast<double>(mh - desiredH)) / static_cast<double>(desiredH);
    const double hzErr =
        std::abs(static_cast<double>(mhz - desiredHz)) / static_cast<double>(std::max(1, desiredHz));
    // Strongly prioritize matching the tablet's aspect ratio (minimal letterboxing), then size, then Hz.
    const double score = aspectErr * 10.0 + sizeErr * 2.0 + hzErr * 0.25;
    if (score < bestScore) {
      bestScore = score;
      bestW = mw;
      bestH = mh;
      bestHz = mhz;
    }
  }

  if (bestW > 0 && bestH > 0 && applyMode(m, bestW, bestH, bestHz)) {
    appliedW = bestW;
    appliedH = bestH;
    appliedHz = bestHz;
    return true;
  }
  return false;
}

bool hasMonitorGap(const MonitorInfo& target, std::string& warning) {
  warning.clear();
  const auto all = list();
  int others = 0;
  for (const auto& other : all) {
    if (!other.attached || other.gdiName == target.gdiName) continue;
    ++others;
    const bool touchesHoriz =
        (target.rect.left == other.rect.right || target.rect.right == other.rect.left) &&
        target.rect.bottom > other.rect.top && target.rect.top < other.rect.bottom;
    const bool touchesVert =
        (target.rect.top == other.rect.bottom || target.rect.bottom == other.rect.top) &&
        target.rect.right > other.rect.left && target.rect.left < other.rect.right;
    if (touchesHoriz || touchesVert) return false;
  }
  if (others == 0) return false;
  warning = "Virtual monitor (" + std::to_string(target.rect.left) + "," +
            std::to_string(target.rect.top) + ") has a gap from your other display(s); open "
            "Windows Display Settings to snap it flush for easy window dragging.";
  return true;
}

}  // namespace display
