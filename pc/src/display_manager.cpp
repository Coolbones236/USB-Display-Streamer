#include "display_manager.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <iterator>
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

namespace {

using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);

RECT mapRectToWorkArea(const RECT& srcRect, const RECT& srcWork, const RECT& dstWork,
                       bool resizable) {
  const int srcWorkW = std::max(1, static_cast<int>(srcWork.right - srcWork.left));
  const int srcWorkH = std::max(1, static_cast<int>(srcWork.bottom - srcWork.top));
  const int dstWorkW = std::max(1, static_cast<int>(dstWork.right - dstWork.left));
  const int dstWorkH = std::max(1, static_cast<int>(dstWork.bottom - dstWork.top));

  int w = std::max(1, static_cast<int>(srcRect.right - srcRect.left));
  int h = std::max(1, static_cast<int>(srcRect.bottom - srcRect.top));
  if (resizable) {
    if (w > dstWorkW) w = dstWorkW;
    if (h > dstWorkH) h = dstWorkH;
  }

  const double relX = static_cast<double>(srcRect.left - srcWork.left) / srcWorkW;
  const double relY = static_cast<double>(srcRect.top - srcWork.top) / srcWorkH;
  int x = dstWork.left + static_cast<int>(std::lround(relX * dstWorkW));
  int y = dstWork.top + static_cast<int>(std::lround(relY * dstWorkH));

  const int maxX = std::max(static_cast<int>(dstWork.left), static_cast<int>(dstWork.right) - w);
  const int maxY = std::max(static_cast<int>(dstWork.top), static_cast<int>(dstWork.bottom) - h);
  x = std::clamp(x, static_cast<int>(dstWork.left), maxX);
  y = std::clamp(y, static_cast<int>(dstWork.top), maxY);
  return RECT{x, y, x + w, y + h};
}

struct RescueContext {
  HMONITOR sourceHmon = nullptr;
  HMONITOR primaryHmon = nullptr;
  MONITORINFO sourceInfo{};
  MONITORINFO primaryInfo{};
  HWND shellWindow = nullptr;
  HWND desktopWindow = nullptr;
  DwmGetWindowAttributeFn dwmGetAttr = nullptr;
  int movedCount = 0;
};

bool isIgnoredShellClass(HWND hwnd) {
  wchar_t cls[64]{};
  if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) <= 0) return false;
  return std::wcscmp(cls, L"Shell_TrayWnd") == 0 ||
         std::wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
         std::wcscmp(cls, L"Progman") == 0 ||
         std::wcscmp(cls, L"WorkerW") == 0 ||
         std::wcscmp(cls, L"ForegroundStaging") == 0 ||
         std::wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0;
}

BOOL CALLBACK rescueWindowProc(HWND hwnd, LPARAM lParam) {
  auto* ctx = reinterpret_cast<RescueContext*>(lParam);
  if (!ctx || !hwnd || hwnd == ctx->shellWindow || hwnd == ctx->desktopWindow) return TRUE;
  if (!IsWindowVisible(hwnd) || IsHungAppWindow(hwnd)) return TRUE;

  const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
  const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  if ((style & WS_CHILD) != 0) return TRUE;
  if ((exStyle & WS_EX_NOACTIVATE) != 0) return TRUE;
  if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_APPWINDOW) == 0) return TRUE;
  if (GetWindow(hwnd, GW_OWNER) != nullptr && (style & WS_CAPTION) == 0) return TRUE;
  if (isIgnoredShellClass(hwnd)) return TRUE;

  if (ctx->dwmGetAttr) {
    DWORD cloaked = 0;
    // Attribute 14 = DWMWA_CLOAKED (skip hidden virtual-desktop & suspended UWP windows).
    if (SUCCEEDED(ctx->dwmGetAttr(hwnd, 14, &cloaked, sizeof(cloaked))) && cloaked != 0) {
      return TRUE;
    }
  }

  const RECT& srcWork = ctx->sourceInfo.rcWork;
  const RECT& dstWork = ctx->primaryInfo.rcWork;
  const bool resizable = (style & WS_THICKFRAME) != 0;

  // 1. Minimized windows whose restore rect sits on the virtual monitor: move their saved
  //    restore position to primary without un-minimizing them.
  if (IsIconic(hwnd)) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return TRUE;
    RECT screenNorm{
        wp.rcNormalPosition.left + dstWork.left,
        wp.rcNormalPosition.top + dstWork.top,
        wp.rcNormalPosition.right + dstWork.left,
        wp.rcNormalPosition.bottom + dstWork.top,
    };
    if (MonitorFromRect(&screenNorm, MONITOR_DEFAULTTONULL) != ctx->sourceHmon) return TRUE;
    const RECT dst = mapRectToWorkArea(screenNorm, srcWork, dstWork, resizable);
    wp.rcNormalPosition.left = dst.left - dstWork.left;
    wp.rcNormalPosition.top = dst.top - dstWork.top;
    wp.rcNormalPosition.right = dst.right - dstWork.left;
    wp.rcNormalPosition.bottom = dst.bottom - dstWork.top;
    if (SetWindowPlacement(hwnd, &wp)) ++ctx->movedCount;
    return TRUE;
  }

  if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != ctx->sourceHmon) return TRUE;

  // 2. Maximized windows: restore onto primary monitor, then re-maximize asynchronously.
  if (IsZoomed(hwnd)) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return TRUE;
    RECT screenNorm{
        wp.rcNormalPosition.left + dstWork.left,
        wp.rcNormalPosition.top + dstWork.top,
        wp.rcNormalPosition.right + dstWork.left,
        wp.rcNormalPosition.bottom + dstWork.top,
    };
    const RECT dst =
        (MonitorFromRect(&screenNorm, MONITOR_DEFAULTTONULL) == ctx->primaryHmon)
            ? mapRectToWorkArea(screenNorm, dstWork, dstWork, resizable)
            : mapRectToWorkArea(screenNorm, srcWork, dstWork, resizable);
    wp.rcNormalPosition.left = dst.left - dstWork.left;
    wp.rcNormalPosition.top = dst.top - dstWork.top;
    wp.rcNormalPosition.right = dst.right - dstWork.left;
    wp.rcNormalPosition.bottom = dst.bottom - dstWork.top;
    wp.flags = 0;
    wp.showCmd = SW_SHOWNORMAL;
    if (SetWindowPlacement(hwnd, &wp)) {
      ShowWindowAsync(hwnd, SW_SHOWMAXIMIZED);
      ++ctx->movedCount;
    }
    return TRUE;
  }

  // 3. Normal, snapped, or borderless-fullscreen windows.
  RECT wr{};
  if (!GetWindowRect(hwnd, &wr)) return TRUE;
  const int origW = static_cast<int>(wr.right - wr.left);
  const int origH = static_cast<int>(wr.bottom - wr.top);
  if (origW <= 0 || origH <= 0) return TRUE;

  const bool borderlessFullscreen =
      (style & WS_CAPTION) == 0 &&
      wr.left <= ctx->sourceInfo.rcMonitor.left && wr.top <= ctx->sourceInfo.rcMonitor.top &&
      wr.right >= ctx->sourceInfo.rcMonitor.right && wr.bottom >= ctx->sourceInfo.rcMonitor.bottom;
  const RECT dst = borderlessFullscreen
                       ? ctx->primaryInfo.rcMonitor
                       : mapRectToWorkArea(wr, srcWork, dstWork, resizable);
  const int newW = static_cast<int>(dst.right - dst.left);
  const int newH = static_cast<int>(dst.bottom - dst.top);
  UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
  if (newW == origW && newH == origH) flags |= SWP_NOSIZE;
  if (SetWindowPos(hwnd, nullptr, dst.left, dst.top, newW, newH, flags)) {
    ++ctx->movedCount;
  }
  return TRUE;
}

}  // namespace

int moveWindowsToPrimary(const MonitorInfo& source) {
  if (!source.attached || source.primary) return 0;

  const POINT srcCenter{
      (source.rect.left + source.rect.right) / 2,
      (source.rect.top + source.rect.bottom) / 2,
  };
  HMONITOR sourceHmon = MonitorFromPoint(srcCenter, MONITOR_DEFAULTTONULL);
  HMONITOR primaryHmon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
  if (!sourceHmon || !primaryHmon || sourceHmon == primaryHmon) return 0;

  RescueContext ctx{};
  ctx.sourceHmon = sourceHmon;
  ctx.primaryHmon = primaryHmon;
  ctx.sourceInfo.cbSize = sizeof(ctx.sourceInfo);
  ctx.primaryInfo.cbSize = sizeof(ctx.primaryInfo);
  if (!GetMonitorInfoW(sourceHmon, &ctx.sourceInfo) ||
      !GetMonitorInfoW(primaryHmon, &ctx.primaryInfo)) {
    return 0;
  }
  ctx.shellWindow = GetShellWindow();
  ctx.desktopWindow = GetDesktopWindow();

  HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  if (dwm) {
    ctx.dwmGetAttr = reinterpret_cast<DwmGetWindowAttributeFn>(
        GetProcAddress(dwm, "DwmGetWindowAttribute"));
  }
  EnumWindows(rescueWindowProc, reinterpret_cast<LPARAM>(&ctx));
  if (dwm) FreeLibrary(dwm);
  return ctx.movedCount;
}

}  // namespace display
