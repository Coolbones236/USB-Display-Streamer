#include "display_manager.h"
#include <algorithm>
#include <cwctype>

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

}  // namespace display
