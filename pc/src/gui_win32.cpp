#include "gui_win32.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "display_manager.h"

#ifndef USB_DISPLAY_VERSION
#define USB_DISPLAY_VERSION "1.0.0"
#endif

namespace gui_win32 {
namespace {

constexpr wchar_t kWindowClass[] = L"UsbDisplayControlWindow";
constexpr UINT kTimerId = 1;
constexpr UINT kTimerPeriodMs = 250;
constexpr UINT kSaveResult = WM_APP + 2;
constexpr UINT kScriptResult = WM_APP + 3;
constexpr UINT kTrayIconMsg = WM_APP + 4;
constexpr UINT kTrayIconId = 1;

constexpr int kDisplayId = 1001;
constexpr int kRefreshDisplaysId = 1006;
constexpr int kWidthId = 1007;
constexpr int kHeightId = 1008;
constexpr int kPortId = 1002;
constexpr int kBitrateId = 1003;
constexpr int kFpsId = 1004;
constexpr int kCodecId = 1005;
constexpr int kEncoderId = 1009;
constexpr int kLanModeId = 1015;
constexpr int kAudioId = 1016;
constexpr int kStartId = 1010;
constexpr int kStopId = 1011;
constexpr int kSaveId = 1012;
constexpr int kAdbId = 1013;
constexpr int kViewerId = 1014;
constexpr int kHideTrayId = 1017;
constexpr int kMatchTabletId = 1018;
constexpr int kDisplaySettingsId = 1019;
constexpr int kCopyTokenId = 1020;
constexpr int kAutoStartId = 1021;
constexpr int kClearLogId = 1022;
constexpr int kMoveWindowsOnStopId = 1023;

constexpr UINT kTrayShowId = 2001;
constexpr UINT kTrayStartId = 2002;
constexpr UINT kTrayStopId = 2003;
constexpr UINT kTrayExitId = 2004;

constexpr int kBaseClientWidth = 668;
constexpr int kBaseClientHeight = 740;

// OBINYX LABS - OBSIDIAN & AMETHYST DESIGN SYSTEM (60-30-10)
constexpr COLORREF kBgColor = RGB(20, 17, 21);             // #141115 Obsidian Void (60%)
constexpr COLORREF kCardColor = RGB(37, 40, 61);           // #25283D Onyx Slate (30%)
constexpr COLORREF kNightshadeColor = RGB(47, 24, 71);     // #2F1847 Nightshade (30% depth)
constexpr COLORREF kCardBorderColor = RGB(58, 66, 86);     // Mist Steel ~22% over Onyx
constexpr COLORREF kDepthBorderColor = RGB(104, 70, 162);  // Amethyst ~40% border
constexpr COLORREF kInputBgColor = RGB(20, 17, 21);        // #141115 Obsidian input
constexpr COLORREF kInputBorderColor = RGB(74, 86, 100);   // Mist Steel ~35%
constexpr COLORREF kTextPrimary = RGB(244, 245, 247);      // #F4F5F7 Quartz White
constexpr COLORREF kTextMuted = RGB(125, 152, 161);        // #7D98A1 Mist Steel
constexpr COLORREF kAccentAmethyst = RGB(116, 79, 198);    // #744FC6 Amethyst Spark (10%)
constexpr COLORREF kAccentHover = RGB(138, 104, 216);      // #8A68D8 Amethyst Hover / Overline
constexpr COLORREF kAccentDark = RGB(91, 59, 166);         // #5B3BA6 Amethyst Pressed
constexpr COLORREF kAccentHighlight = RGB(196, 181, 253);  // #C4B5FD Soft Amethyst Highlight
constexpr COLORREF kBtnSecondaryBg = RGB(20, 17, 21);      // #141115 Obsidian button
constexpr COLORREF kBtnSecondaryHover = RGB(45, 31, 68);   // Amethyst 18% tint on Obsidian
constexpr COLORREF kBtnSecondaryPressed = RGB(47, 24, 71); // #2F1847 Nightshade
constexpr COLORREF kBtnSecondaryBorder = RGB(82, 96, 112); // Mist Steel ~45%
constexpr COLORREF kBtnDisabledBg = RGB(28, 26, 36);
constexpr COLORREF kBtnDisabledText = RGB(96, 108, 120);
constexpr COLORREF kDangerBg = RGB(52, 20, 29);
constexpr COLORREF kDangerHover = RGB(74, 24, 36);
constexpr COLORREF kDangerPressed = RGB(96, 28, 42);
constexpr COLORREF kStatusGreen = RGB(74, 222, 128);       // #4ADE80 Success
constexpr COLORREF kStatusAmber = RGB(245, 158, 11);       // #F59E0B Warning
constexpr COLORREF kStatusRed = RGB(248, 113, 113);        // #F87171 Error / Stop
constexpr wchar_t kRunRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunRegValue[] = L"USBDisplayStreamer";
std::mutex configFileMutex;

const wchar_t* const kEncoderOptions[] = {L"auto", L"nvenc", L"amf", L"qsv", L"mf", L"software"};
const char* const kEncoderValues[] = {"auto", "nvenc", "amf", "qsv", "mf", "software"};

struct ScriptCompletion {
  int scriptId = 0;
  DWORD exitCode = ERROR_GEN_FAILURE;
  DWORD launchError = ERROR_SUCCESS;
  std::string output;
};

struct ScriptResultQueue {
  std::mutex mutex;
  std::optional<ScriptCompletion> adb;
  std::optional<ScriptCompletion> viewer;
};

struct WindowData {
  std::string configPath;
  std::string pairingTokenHex;
  StreamConfig config;
  StreamConfig activeConfig;
  HostControlState* state = nullptr;
  std::atomic<bool>* processRunning = nullptr;
  UINT dpi = 96;
  HFONT font = nullptr;
  HFONT boldFont = nullptr;
  HFONT titleFont = nullptr;
  HFONT heroMetricFont = nullptr;
  HFONT overlineFont = nullptr;
  HFONT monoFont = nullptr;
  HFONT monoBoldFont = nullptr;
  HBRUSH bgBrush = nullptr;
  HBRUSH cardBrush = nullptr;
  HBRUSH inputBrush = nullptr;
  HICON appIcon = nullptr;
  bool trayAdded = false;
  HWND hoveredButton = nullptr;
  std::wstring heroPrimaryText = L"READY";
  std::wstring heroSpecText = L"Auto encoder  \u2022  USB / LAN";
  std::wstring heroRttText = L"RTT -- ms  |  0 dropped";
  std::wstring heroLanText;
  int heroStatusKind = -1;  // 0=stopped, 1=waiting, 2=connected
  HWND display = nullptr;
  HWND refreshDisplays = nullptr;
  HWND width = nullptr;
  HWND height = nullptr;
  HWND matchTablet = nullptr;
  HWND port = nullptr;
  HWND bitrate = nullptr;
  HWND fps = nullptr;
  HWND codec = nullptr;
  HWND encoder = nullptr;
  HWND lanMode = nullptr;
  HWND audioEnabled = nullptr;
  HWND autoStart = nullptr;
  HWND moveWindowsOnStop = nullptr;
  HWND start = nullptr;
  HWND stop = nullptr;
  HWND save = nullptr;
  HWND adbCheck = nullptr;
  HWND viewer = nullptr;
  HWND displaySettings = nullptr;
  HWND copyToken = nullptr;
  HWND clearLog = nullptr;
  HWND hideTray = nullptr;
  HWND status = nullptr;
  std::vector<HWND> allControls;
  std::vector<HWND> mutedLabels;
  std::deque<std::wstring> logLines;
  bool adbRunning = false;
  bool viewerRunning = false;
  std::shared_ptr<ScriptResultQueue> scriptResults =
      std::make_shared<ScriptResultQueue>();
};

constexpr wchar_t kOrigButtonProcProp[] = L"ObinyxOrigBtnProc";
constexpr wchar_t kWindowDataProp[] = L"ObinyxWinData";

LRESULT CALLBACK hoverButtonProc(HWND button, UINT msg, WPARAM wParam, LPARAM lParam) {
  auto origProc = reinterpret_cast<WNDPROC>(GetPropW(button, kOrigButtonProcProp));
  auto* data = reinterpret_cast<WindowData*>(GetPropW(button, kWindowDataProp));
  if (msg == WM_MOUSEMOVE && data && data->hoveredButton != button) {
    data->hoveredButton = button;
    TRACKMOUSEEVENT tme{};
    tme.cbSize = sizeof(tme);
    tme.dwFlags = TME_LEAVE;
    tme.hwndTrack = button;
    TrackMouseEvent(&tme);
    InvalidateRect(button, nullptr, FALSE);
  } else if (msg == WM_MOUSELEAVE && data && data->hoveredButton == button) {
    data->hoveredButton = nullptr;
    InvalidateRect(button, nullptr, FALSE);
  } else if (msg == WM_NCDESTROY) {
    RemovePropW(button, kOrigButtonProcProp);
    RemovePropW(button, kWindowDataProp);
  }
  return origProc ? CallWindowProcW(origProc, button, msg, wParam, lParam)
                  : DefWindowProcW(button, msg, wParam, lParam);
}

struct Surface32 {
  int w = 0;
  int h = 0;
  HDC dc = nullptr;
  HBITMAP bmp = nullptr;
  HGDIOBJ oldBmp = nullptr;
  uint32_t* px = nullptr;

  bool create(HDC refDc, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    w = width;
    h = height;
    dc = CreateCompatibleDC(refDc);
    if (!dc) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    bmp = CreateDIBSection(refDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
      destroy();
      return false;
    }
    px = static_cast<uint32_t*>(bits);
    oldBmp = SelectObject(dc, bmp);
    return true;
  }

  void destroy() {
    if (dc && oldBmp) SelectObject(dc, oldBmp);
    if (bmp) DeleteObject(bmp);
    if (dc) DeleteDC(dc);
    dc = nullptr;
    bmp = nullptr;
    oldBmp = nullptr;
    px = nullptr;
    w = h = 0;
  }

  ~Surface32() { destroy(); }

  static COLORREF lerpColor(COLORREF a, COLORREF b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    const int r = static_cast<int>(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t + 0.5f);
    const int g = static_cast<int>(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t + 0.5f);
    const int bl = static_cast<int>(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t + 0.5f);
    return RGB(r, g, bl);
  }

  void clear(COLORREF c) {
    const uint32_t val =
        0xFF000000u | (static_cast<uint32_t>(GetRValue(c)) << 16) |
        (static_cast<uint32_t>(GetGValue(c)) << 8) | static_cast<uint32_t>(GetBValue(c));
    std::fill_n(px, static_cast<std::size_t>(w) * static_cast<std::size_t>(h), val);
  }

  void blendPixel(int x, int y, COLORREF c, float a) {
    if (x < 0 || x >= w || y < 0 || y >= h || a <= 0.f) return;
    if (a > 1.f) a = 1.f;
    uint32_t& dst = px[y * w + x];
    const float inv = 1.f - a;
    const int dr = static_cast<int>((dst >> 16) & 0xFF);
    const int dg = static_cast<int>((dst >> 8) & 0xFF);
    const int db = static_cast<int>(dst & 0xFF);
    const int r = static_cast<int>(GetRValue(c) * a + dr * inv + 0.5f);
    const int g = static_cast<int>(GetGValue(c) * a + dg * inv + 0.5f);
    const int b = static_cast<int>(GetBValue(c) * a + db * inv + 0.5f);
    dst = 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
          (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
  }

  void fillRoundedRect(float x, float y, float rw, float rh, float radius,
                       COLORREF c0, COLORREF c1, bool diagonal,
                       COLORREF borderRgb, float borderAlpha = 1.f, float borderWidth = 1.f) {
    const float r = std::min(radius, std::min(rw, rh) * 0.5f);
    const float cx = x + rw * 0.5f;
    const float cy = y + rh * 0.5f;
    const float bx = rw * 0.5f - r;
    const float by = rh * 0.5f - r;
    const int x0 = std::max(0, static_cast<int>(std::floor(x)) - 1);
    const int y0 = std::max(0, static_cast<int>(std::floor(y)) - 1);
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(x + rw)) + 1);
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(y + rh)) + 1);

    for (int py = y0; py <= y1; ++py) {
      const float dy = std::abs((py + 0.5f) - cy) - by;
      const float ny = (py + 0.5f - y) / std::max(1.f, rh);
      for (int pxPos = x0; pxPos <= x1; ++pxPos) {
        const float dx = std::abs((pxPos + 0.5f) - cx) - bx;
        const float ox = std::max(dx, 0.f);
        const float oy = std::max(dy, 0.f);
        const float dist = std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.f) - r;
        const float fillA = std::clamp(0.5f - dist, 0.f, 1.f);
        if (fillA > 0.f) {
          COLORREF fill = c0;
          if (c0 != c1) {
            const float nx = (pxPos + 0.5f - x) / std::max(1.f, rw);
            fill = lerpColor(c0, c1, diagonal ? (nx + ny) * 0.5f : ny);
          }
          blendPixel(pxPos, py, fill, fillA);
        }
        if (borderAlpha > 0.f && borderWidth > 0.f) {
          const float ring = std::clamp(0.5f - std::abs(dist + borderWidth * 0.5f) +
                                            (borderWidth - 1.f) * 0.5f,
                                        0.f, 1.f);
          if (ring > 0.f) blendPixel(pxPos, py, borderRgb, ring * borderAlpha);
        }
      }
    }
  }

  void fillCircle(float cx, float cy, float radius, COLORREF c, float alpha = 1.f) {
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - radius - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - radius - 1.f)));
    const int x1 = std::min(w - 1, static_cast<int>(std::ceil(cx + radius + 1.f)));
    const int y1 = std::min(h - 1, static_cast<int>(std::ceil(cy + radius + 1.f)));
    for (int py = y0; py <= y1; ++py) {
      for (int pxPos = x0; pxPos <= x1; ++pxPos) {
        const float dx = (pxPos + 0.5f) - cx;
        const float dy = (py + 0.5f) - cy;
        const float d = std::sqrt(dx * dx + dy * dy) - radius;
        const float a = std::clamp(0.5f - d, 0.f, 1.f) * alpha;
        if (a > 0.f) blendPixel(pxPos, py, c, a);
      }
    }
  }

  void drawLineAA(float x0, float y0, float x1, float y1, float thickness,
                  COLORREF c0, COLORREF c1) {
    const float lx = x1 - x0;
    const float ly = y1 - y0;
    const float lenSq = std::max(1e-4f, lx * lx + ly * ly);
    const float halfW = thickness * 0.5f;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - halfW - 1.f)));
    const int maxX = std::min(w - 1, static_cast<int>(std::ceil(std::max(x0, x1) + halfW + 1.f)));
    const int minY = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - halfW - 1.f)));
    const int maxY = std::min(h - 1, static_cast<int>(std::ceil(std::max(y0, y1) + halfW + 1.f)));
    for (int py = minY; py <= maxY; ++py) {
      for (int pxPos = minX; pxPos <= maxX; ++pxPos) {
        const float t = std::clamp(((pxPos + 0.5f - x0) * lx + (py + 0.5f - y0) * ly) / lenSq,
                                   0.f, 1.f);
        const float nx = x0 + t * lx;
        const float ny = y0 + t * ly;
        const float dx = (pxPos + 0.5f) - nx;
        const float dy = (py + 0.5f) - ny;
        const float d = std::sqrt(dx * dx + dy * dy) - halfW;
        const float a = std::clamp(0.5f - d, 0.f, 1.f);
        if (a > 0.f) blendPixel(pxPos, py, lerpColor(c0, c1, t), a);
      }
    }
  }
};

// Renders the Obinyx Labs geometric Obsidian & Amethyst crest badge.
void drawObinyxCrest(Surface32& s, float x, float y, float size) {
  s.fillRoundedRect(x, y, size, size, size * 0.26f, kCardColor, kNightshadeColor, true,
                    kAccentHover, 0.95f, 1.2f);
  // Subtle geometric dual-screen / hexagonal prism silhouette inside the crest
  const float pad = size * 0.20f;
  const float inner = size - pad * 2.f;
  s.fillRoundedRect(x + pad, y + pad + inner * 0.12f, inner * 0.68f, inner * 0.58f,
                    size * 0.08f, kTextPrimary, kTextMuted, true, kAccentHover, 0.45f, 1.f);
  s.fillRoundedRect(x + pad + inner * 0.34f, y + pad + inner * 0.32f, inner * 0.66f, inner * 0.58f,
                    size * 0.08f, kBgColor, kNightshadeColor, true, kAccentAmethyst, 0.95f, 1.1f);
  // Signature Obinyx Amethyst diagonal spark slash
  s.drawLineAA(x + size * 0.76f, y + size * 0.22f, x + size * 0.26f, y + size * 0.78f,
               std::max(1.8f, size * 0.07f), kAccentHighlight, kAccentAmethyst);
}

int scale(int value, UINT dpi) {
  return MulDiv(value, static_cast<int>(dpi), 96);
}

float scaleF(float value, UINT dpi) {
  return value * static_cast<float>(dpi) / 96.f;
}

HFONT createFont(UINT dpi, int pointSize, int weight, const wchar_t* face) {
  return CreateFontW(-MulDiv(pointSize, static_cast<int>(dpi), 72), 0, 0, 0, weight, FALSE, FALSE,
                     FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

void applyDarkTitleBar(HWND window) {
  HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  if (!dwm) return;
  using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
      GetProcAddress(dwm, "DwmSetWindowAttribute"));
  if (fn) {
    BOOL dark = TRUE;
    // Attribute 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win11 / Win10 20H1+); 19 = older Win10.
    if (FAILED(fn(window, 20, &dark, sizeof(dark)))) {
      fn(window, 19, &dark, sizeof(dark));
    }
    // Windows 11 22000+: tint native title bar to Obsidian Void (#141115) & Quartz White text.
    const COLORREF captionColor = kBgColor;
    const COLORREF textColor = kTextPrimary;
    const COLORREF borderColor = kCardBorderColor;
    fn(window, 35, &captionColor, sizeof(captionColor));
    fn(window, 36, &textColor, sizeof(textColor));
    fn(window, 34, &borderColor, sizeof(borderColor));
  }
  FreeLibrary(dwm);
}

void disableControlTheme(HWND control) {
  HMODULE ux = LoadLibraryW(L"uxtheme.dll");
  if (!ux) return;
  using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
  auto fn = reinterpret_cast<SetWindowThemeFn>(GetProcAddress(ux, "SetWindowTheme"));
  if (fn) fn(control, L"", L"");
  FreeLibrary(ux);
}

std::wstring toWide(const std::string& value) {
  if (value.empty()) return {};
  UINT codePage = CP_UTF8;
  DWORD flags = MB_ERR_INVALID_CHARS;
  int count = MultiByteToWideChar(codePage, flags, value.data(),
                                  static_cast<int>(value.size()), nullptr, 0);
  if (count <= 0) {
    codePage = CP_ACP;
    flags = 0;
    count = MultiByteToWideChar(codePage, flags, value.data(),
                                static_cast<int>(value.size()), nullptr, 0);
  }
  if (count <= 0) return {};
  std::wstring result(static_cast<std::size_t>(count), L'\0');
  MultiByteToWideChar(codePage, flags, value.data(), static_cast<int>(value.size()),
                      result.data(), count);
  return result;
}

std::string toUtf8(const std::wstring& value) {
  if (value.empty()) return {};
  const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                        static_cast<int>(value.size()), nullptr, 0,
                                        nullptr, nullptr);
  if (count <= 0) return {};
  std::string result(static_cast<std::size_t>(count), '\0');
  WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                      result.data(), count, nullptr, nullptr);
  return result;
}

void setText(HWND control, const std::wstring& text) {
  SetWindowTextW(control, text.c_str());
}

std::wstring getText(HWND control) {
  const int length = GetWindowTextLengthW(control);
  std::wstring result(static_cast<std::size_t>(length) + 1, L'\0');
  const int copied = GetWindowTextW(control, result.data(), length + 1);
  result.resize(static_cast<std::size_t>(copied));
  return result;
}

HWND addControl(WindowData& data, HWND parent, const wchar_t* type, const wchar_t* text,
                DWORD style, int x, int y, int width, int height, int id = 0) {
  HWND control = CreateWindowExW(
      0, type, text, WS_CHILD | WS_VISIBLE | style, scale(x, data.dpi), scale(y, data.dpi),
      scale(width, data.dpi), scale(height, data.dpi), parent,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  if (data.font) {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(data.font), TRUE);
  }
  data.allControls.push_back(control);
  return control;
}

HWND addLabel(WindowData& data, HWND parent, const wchar_t* text, int x, int y, int width = 140,
              bool muted = true) {
  HWND ctrl = addControl(data, parent, L"STATIC", text, SS_LEFT | SS_CENTERIMAGE, x, y, width, 24);
  if (muted) data.mutedLabels.push_back(ctrl);
  return ctrl;
}

HWND addButton(WindowData& data, HWND parent, const wchar_t* text, int x, int y, int width,
               int height, int id) {
  HWND ctrl = addControl(data, parent, L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, x, y, width,
                         height, id);
  SetPropW(ctrl, kWindowDataProp, reinterpret_cast<HANDLE>(&data));
  WNDPROC orig = reinterpret_cast<WNDPROC>(
      SetWindowLongPtrW(ctrl, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hoverButtonProc)));
  SetPropW(ctrl, kOrigButtonProcProp, reinterpret_cast<HANDLE>(orig));
  return ctrl;
}

HWND addCheckbox(WindowData& data, HWND parent, const wchar_t* text, int x, int y, int width,
                 int height, int id) {
  HWND ctrl = addControl(data, parent, L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, width,
                         height, id);
  disableControlTheme(ctrl);
  return ctrl;
}

bool parsePositiveInt(HWND control, int minimum, int maximum, int& value) {
  const std::wstring text = getText(control);
  if (text.empty()) return false;
  wchar_t* end = nullptr;
  errno = 0;
  const long parsed = std::wcstol(text.c_str(), &end, 10);
  if (errno == ERANGE || end == text.c_str() || *end != L'\0' ||
      parsed < minimum || parsed > maximum) return false;
  value = static_cast<int>(parsed);
  return true;
}

void populateDisplays(WindowData& data, bool preserveText) {
  const std::wstring currentText = preserveText ? getText(data.display)
                                                : toWide(data.config.displayName);
  SendMessageW(data.display, CB_RESETCONTENT, 0, 0);
  std::set<std::wstring> seen;
  const auto monitors = display::list();
  for (const auto& mon : monitors) {
    if (!mon.attached) continue;
    if (!mon.deviceString.empty() && seen.insert(mon.deviceString).second) {
      SendMessageW(data.display, CB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(mon.deviceString.c_str()));
    }
    if (!mon.gdiName.empty() && seen.insert(mon.gdiName).second) {
      SendMessageW(data.display, CB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(mon.gdiName.c_str()));
    }
  }
  setText(data.display, currentText);
}

bool readControls(WindowData& data, StreamConfig& config, std::wstring& error) {
  config.displayName = toUtf8(getText(data.display));
  if (config.displayName.empty()) {
    error = L"Display name cannot be empty.";
    return false;
  }
  if (config.displayName.find_first_of("\r\n;#") != std::string::npos) {
    error = L"Display name cannot contain line breaks, semicolons, or #.";
    return false;
  }
  if (!parsePositiveInt(data.width, 64, 8192, config.width) || (config.width & 1) != 0) {
    error = L"Width must be an even integer from 64 to 8192.";
    return false;
  }
  if (!parsePositiveInt(data.height, 64, 8192, config.height) || (config.height & 1) != 0) {
    error = L"Height must be an even integer from 64 to 8192.";
    return false;
  }
  if (!parsePositiveInt(data.port, 1, 65535, config.port)) {
    error = L"Port must be from 1 to 65535.";
    return false;
  }
  if (!parsePositiveInt(data.bitrate, 100, 200000, config.bitrateKbps)) {
    error = L"Bitrate must be from 100 to 200000 kbps.";
    return false;
  }
  if (!parsePositiveInt(data.fps, 1, 240, config.fps)) {
    error = L"FPS must be from 1 to 240.";
    return false;
  }
  const LRESULT codecSel = SendMessageW(data.codec, CB_GETCURSEL, 0, 0);
  if (codecSel == CB_ERR) {
    error = L"Select a codec.";
    return false;
  }
  config.codec = codecSel == 1 ? "hevc" : "h264";

  const LRESULT encSel = SendMessageW(data.encoder, CB_GETCURSEL, 0, 0);
  if (encSel < 0 || static_cast<std::size_t>(encSel) >= std::size(kEncoderValues)) {
    config.encoder = "auto";
  } else {
    config.encoder = kEncoderValues[encSel];
  }

  const bool lanChecked = SendMessageW(data.lanMode, BM_GETCHECK, 0, 0) == BST_CHECKED;
  config.bindAddress = lanChecked ? "0.0.0.0" : "127.0.0.1";
  config.audioEnabled = SendMessageW(data.audioEnabled, BM_GETCHECK, 0, 0) == BST_CHECKED;
  config.matchTabletMode = SendMessageW(data.matchTablet, BM_GETCHECK, 0, 0) == BST_CHECKED;
  config.moveWindowsOnStop =
      SendMessageW(data.moveWindowsOnStop, BM_GETCHECK, 0, 0) == BST_CHECKED;
  return true;
}

std::wstring modulePath() {
  std::vector<wchar_t> path(32768);
  const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                          static_cast<DWORD>(path.size()));
  if (length == 0 || length >= path.size()) return {};
  return std::wstring(path.data(), length);
}

std::wstring parentPath(const std::wstring& path) {
  const auto separator = path.find_last_of(L"\\/");
  return separator == std::wstring::npos ? std::wstring{} : path.substr(0, separator);
}

std::wstring resolveFromExecutable(const std::wstring& path) {
  if (path.empty()) return {};
  const bool rooted = path.front() == L'\\' || path.front() == L'/' ||
                      (path.size() > 1 && path[1] == L':');
  std::wstring candidate = path;
  if (!rooted) {
    const std::wstring executableDirectory = parentPath(modulePath());
    if (!executableDirectory.empty()) candidate = executableDirectory + L"\\" + path;
  }
  std::vector<wchar_t> absolutePath(32768);
  const DWORD length = GetFullPathNameW(candidate.c_str(),
                                        static_cast<DWORD>(absolutePath.size()),
                                        absolutePath.data(), nullptr);
  if (length == 0 || length >= absolutePath.size()) return candidate;
  return std::wstring(absolutePath.data(), length);
}

bool isFile(const std::wstring& path) {
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring findScript(const wchar_t* scriptName) {
  std::wstring directory = parentPath(modulePath());
  for (int level = 0; level < 4 && !directory.empty(); ++level) {
    const std::wstring besideExecutable = directory + L"\\" + scriptName;
    if (isFile(besideExecutable)) return besideExecutable;
    const std::wstring candidate = directory + L"\\scripts\\" + scriptName;
    if (isFile(candidate)) return candidate;
    directory = parentPath(directory);
  }
  return {};
}

std::wstring quote(const std::wstring& value) {
  std::wstring result = L"\"";
  for (wchar_t ch : value) {
    if (ch == L'"') result += L'\\';
    result += ch;
  }
  result += L'"';
  return result;
}

std::wstring normalizeNewlines(const std::wstring& text) {
  std::wstring out;
  out.reserve(text.size() + 16);
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) out += L"\r\n";
    else out += text[i];
  }
  return out;
}

HICON createAppIcon() {
  constexpr int kSize = 32;
  HDC hdc = GetDC(nullptr);
  Surface32 s;
  const bool ok = s.create(hdc, kSize, kSize);
  if (hdc) ReleaseDC(nullptr, hdc);
  if (!ok) return LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
  std::fill_n(s.px, static_cast<std::size_t>(kSize) * kSize, 0x00000000u);
  drawObinyxCrest(s, 1.f, 1.f, static_cast<float>(kSize - 2));

  HBITMAP maskBmp = CreateBitmap(kSize, kSize, 1, 1, nullptr);
  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmColor = s.bmp;
  ii.hbmMask = maskBmp;
  HICON icon = CreateIconIndirect(&ii);
  if (maskBmp) DeleteObject(maskBmp);
  return icon ? icon : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
}

bool isAutoStartEnabled() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD type = 0;
  DWORD size = 0;
  const bool exists =
      RegQueryValueExW(key, kRunRegValue, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
      (type == REG_SZ || type == REG_EXPAND_SZ) && size > sizeof(wchar_t);
  RegCloseKey(key);
  return exists;
}

bool setAutoStartEnabled(bool enable) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                      nullptr) != ERROR_SUCCESS) {
    return false;
  }
  LSTATUS status = ERROR_SUCCESS;
  if (enable) {
    const std::wstring exe = modulePath();
    if (exe.empty()) {
      RegCloseKey(key);
      return false;
    }
    const std::wstring cmd = quote(exe) + L" --minimized";
    status = RegSetValueExW(key, kRunRegValue, 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
  } else {
    status = RegDeleteValueW(key, kRunRegValue);
    if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
  }
  RegCloseKey(key);
  return status == ERROR_SUCCESS;
}

std::wstring detectLanIpv4Summary(int port) {
  char hostName[256]{};
  if (gethostname(hostName, sizeof(hostName)) != 0) return L"Unavailable";
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(hostName, nullptr, &hints, &res) != 0 || !res) return L"Unavailable";
  std::set<std::string> ips;
  for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
    const auto* sin = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
    char buf[INET_ADDRSTRLEN]{};
    if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
      std::string ip(buf);
      if (ip.rfind("127.", 0) != 0 && ip.rfind("169.254.", 0) != 0) ips.insert(std::move(ip));
    }
  }
  freeaddrinfo(res);
  if (ips.empty()) return L"127.0.0.1:" + std::to_wstring(port) + L" (USB only)";
  std::wstring out;
  int count = 0;
  for (const auto& ip : ips) {
    if (count++ > 0) out += L", ";
    out += toWide(ip) + L":" + std::to_wstring(port);
    if (count >= 2) break;
  }
  return out + L" (AES-128-GCM)";
}

bool copyTextToClipboard(HWND owner, const std::wstring& text) {
  if (!OpenClipboard(owner)) return false;
  EmptyClipboard();
  const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!mem) {
    CloseClipboard();
    return false;
  }
  void* dst = GlobalLock(mem);
  if (dst) {
    std::memcpy(dst, text.c_str(), bytes);
    GlobalUnlock(mem);
  }
  const bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
  if (!ok) GlobalFree(mem);
  CloseClipboard();
  return ok;
}

void addTrayIcon(HWND window, WindowData& data) {
  if (data.trayAdded) return;
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = window;
  nid.uID = kTrayIconId;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  nid.uCallbackMessage = kTrayIconMsg;
  nid.hIcon = data.appIcon ? data.appIcon : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
  const std::wstring trayTip = L"USB Display Streamer v" + toWide(USB_DISPLAY_VERSION);
  wcsncpy_s(nid.szTip, trayTip.c_str(), _TRUNCATE);
  if (Shell_NotifyIconW(NIM_ADD, &nid)) {
    data.trayAdded = true;
  }
}

void removeTrayIcon(HWND window, WindowData& data) {
  if (!data.trayAdded) return;
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = window;
  nid.uID = kTrayIconId;
  Shell_NotifyIconW(NIM_DELETE, &nid);
  data.trayAdded = false;
}

void restoreFromTray(HWND window) {
  ShowWindow(window, SW_SHOWNORMAL);
  ShowWindow(window, SW_RESTORE);
  SetForegroundWindow(window);
}

void showTrayMenu(HWND window, WindowData& data) {
  HMENU menu = CreatePopupMenu();
  if (!menu) return;
  const bool streaming = data.state->isStreaming();
  AppendMenuW(menu, MF_STRING, kTrayShowId, L"Show Control Window");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING | (streaming ? MF_GRAYED : 0), kTrayStartId, L"Start Stream");
  AppendMenuW(menu, MF_STRING | (streaming ? 0 : MF_GRAYED), kTrayStopId, L"Stop Stream");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kTrayExitId, L"Exit");

  POINT pt{};
  GetCursorPos(&pt);
  SetForegroundWindow(window);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, window, nullptr);
  PostMessageW(window, WM_NULL, 0, 0);
  DestroyMenu(menu);
}

ScriptCompletion runPowerShell(int scriptId, const std::wstring& script,
                               const std::wstring& arguments) {
  ScriptCompletion result;
  result.scriptId = scriptId;
  if (script.empty()) {
    result.launchError = ERROR_FILE_NOT_FOUND;
    return result;
  }

  SECURITY_ATTRIBUTES security{};
  security.nLength = sizeof(security);
  security.bInheritHandle = TRUE;
  HANDLE readPipe = nullptr;
  HANDLE writePipe = nullptr;
  if (!CreatePipe(&readPipe, &writePipe, &security, 0)) {
    result.launchError = GetLastError();
    return result;
  }
  if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0)) {
    result.launchError = GetLastError();
    CloseHandle(readPipe);
    CloseHandle(writePipe);
    return result;
  }

  std::wstring command = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File " +
                         quote(script) + arguments;
  std::vector<wchar_t> mutableCommand(command.begin(), command.end());
  mutableCommand.push_back(L'\0');
  std::wstring directory = parentPath(script);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  startup.hStdOutput = writePipe;
  startup.hStdError = writePipe;
  PROCESS_INFORMATION process{};
  const BOOL created = CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr,
                                      TRUE, CREATE_NO_WINDOW, nullptr,
                                      directory.c_str(), &startup, &process);
  const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
  CloseHandle(writePipe);
  if (!created) {
    CloseHandle(readPipe);
    result.launchError = createError;
    return result;
  }

  CloseHandle(process.hThread);
  constexpr std::size_t kMaxCapturedOutput = 128 * 1024;
  char buffer[4096];
  for (;;) {
    DWORD bytesRead = 0;
    if (!ReadFile(readPipe, buffer, sizeof(buffer), &bytesRead, nullptr)) {
      const DWORD readError = GetLastError();
      if (readError != ERROR_BROKEN_PIPE) result.launchError = readError;
      break;
    }
    if (bytesRead == 0) break;
    const std::size_t available = kMaxCapturedOutput - result.output.size();
    const std::size_t toAppend = (bytesRead < available) ? bytesRead : available;
    result.output.append(buffer, toAppend);
  }
  CloseHandle(readPipe);

  const DWORD waitResult = WaitForSingleObject(process.hProcess, INFINITE);
  BOOL gotExitCode = FALSE;
  if (waitResult == WAIT_OBJECT_0) {
    gotExitCode = GetExitCodeProcess(process.hProcess, &result.exitCode);
    if (!gotExitCode) result.launchError = GetLastError();
  } else {
    result.launchError = waitResult == WAIT_FAILED ? GetLastError() : ERROR_PROCESS_ABORTED;
  }
  CloseHandle(process.hProcess);
  return result;
}

bool startBackground(std::function<void()> action) {
  try {
    std::thread(std::move(action)).detach();
    return true;
  } catch (...) {
    return false;
  }
}

void renderActivityLog(WindowData& data) {
  if (!data.status) return;
  std::wstring combined;
  for (std::size_t i = 0; i < data.logLines.size(); ++i) {
    if (i > 0) combined += L"\r\n";
    combined += data.logLines[i];
  }
  setText(data.status, combined);
  const int len = static_cast<int>(combined.size());
  SendMessageW(data.status, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
  SendMessageW(data.status, EM_SCROLLCARET, 0, 0);
}

void appendActivityLog(WindowData& data, const std::wstring& text) {
  if (text.empty()) return;
  constexpr std::size_t kMaxLogLines = 250;
  std::wstring normalized = normalizeNewlines(text);
  std::size_t start = 0;
  while (start <= normalized.size()) {
    const auto crlf = normalized.find(L"\r\n", start);
    const std::wstring line = (crlf == std::wstring::npos)
                                  ? normalized.substr(start)
                                  : normalized.substr(start, crlf - start);
    if (!line.empty()) {
      if (data.logLines.size() >= kMaxLogLines) data.logLines.pop_front();
      data.logLines.push_back(line);
    }
    if (crlf == std::wstring::npos) break;
    start = crlf + 2;
  }
  renderActivityLog(data);
}

void setStatus(WindowData& data, const std::wstring& text) {
  appendActivityLog(data, text);
}

void destroyFonts(WindowData& data) {
  auto delFont = [](HFONT& f) {
    if (f) { DeleteObject(f); f = nullptr; }
  };
  delFont(data.font);
  delFont(data.boldFont);
  delFont(data.titleFont);
  delFont(data.heroMetricFont);
  delFont(data.overlineFont);
  delFont(data.monoFont);
  delFont(data.monoBoldFont);
}

void drawOwnerButton(const WindowData& data, const DRAWITEMSTRUCT* dis) {
  if (!dis) return;
  HDC hdc = dis->hDC;
  RECT rc = dis->rcItem;
  const int bw = rc.right - rc.left;
  const int bh = rc.bottom - rc.top;
  if (bw <= 0 || bh <= 0) return;

  const int id = static_cast<int>(dis->CtlID);
  const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
  const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
  const bool focused = (dis->itemState & ODS_FOCUS) != 0;
  const bool hovered = !disabled && (data.hoveredButton == dis->hwndItem);

  const bool primary = (id == kStartId);
  const bool amethystOutline = (id == kSaveId);
  const bool danger = (id == kStopId);

  COLORREF fill0 = kBtnSecondaryBg;
  COLORREF fill1 = kBtnSecondaryBg;
  bool diagGrad = false;
  COLORREF border = hovered ? kAccentHover : (focused ? kAccentAmethyst : kBtnSecondaryBorder);
  COLORREF text = kTextPrimary;

  if (disabled) {
    fill0 = fill1 = kBtnDisabledBg;
    border = kCardBorderColor;
    text = kBtnDisabledText;
  } else if (primary) {
    fill0 = pressed ? kAccentDark : (hovered ? kAccentHover : kAccentAmethyst);
    fill1 = pressed ? kNightshadeColor : (hovered ? kAccentAmethyst : kAccentDark);
    diagGrad = true;
    border = focused ? kAccentHighlight : (hovered ? kAccentHighlight : kAccentAmethyst);
    text = kTextPrimary;
  } else if (amethystOutline) {
    fill0 = pressed ? kAccentDark : (hovered ? kAccentAmethyst : kNightshadeColor);
    fill1 = fill0;
    border = hovered ? kAccentHighlight : kAccentAmethyst;
    text = kTextPrimary;
  } else if (danger) {
    fill0 = fill1 = pressed ? kDangerPressed : (hovered ? kDangerHover : kDangerBg);
    border = hovered ? kTextPrimary : kStatusRed;
    text = kStatusRed;
  } else if (pressed) {
    fill0 = fill1 = kBtnSecondaryPressed;
    border = kAccentHover;
  } else if (hovered) {
    fill0 = fill1 = kBtnSecondaryHover;
  }

  // Match outer card/canvas behind anti-aliased rounded corners.
  COLORREF outerBg = kBgColor;
  if (id == kRefreshDisplaysId || id == kDisplaySettingsId || id == kClearLogId) {
    outerBg = kCardColor;
  } else if (id == kStartId) {
    outerBg = Surface32::lerpColor(kCardColor, kNightshadeColor, 0.48f);
  } else if (id == kStopId) {
    outerBg = Surface32::lerpColor(kCardColor, kNightshadeColor, 0.63f);
  } else if (id == kSaveId) {
    outerBg = Surface32::lerpColor(kCardColor, kNightshadeColor, 0.79f);
  }

  Surface32 surf;
  if (!surf.create(hdc, bw, bh)) return;
  surf.clear(outerBg);
  surf.fillRoundedRect(0.5f, 0.5f, static_cast<float>(bw - 1), static_cast<float>(bh - 1),
                       static_cast<float>(scale(8, data.dpi)), fill0, fill1, diagGrad,
                       border, 1.f, 1.f);

  wchar_t label[128]{};
  GetWindowTextW(dis->hwndItem, label, static_cast<int>(std::size(label)));
  SetBkMode(surf.dc, TRANSPARENT);
  SetTextColor(surf.dc, text);
  HFONT useFont = (primary || amethystOutline || danger) ? data.boldFont : data.font;
  HGDIOBJ oldFont = useFont ? SelectObject(surf.dc, useFont) : nullptr;
  RECT textRc{0, pressed ? 1 : 0, bw, bh + (pressed ? 1 : 0)};
  DrawTextW(surf.dc, label, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  if (oldFont) SelectObject(surf.dc, oldFont);

  BitBlt(hdc, rc.left, rc.top, bw, bh, surf.dc, 0, 0, SRCCOPY);
}

void paintChrome(HWND window, const WindowData& data) {
  PAINTSTRUCT ps{};
  HDC hdc = BeginPaint(window, &ps);
  RECT client{};
  GetClientRect(window, &client);
  const int cw = client.right - client.left;
  const int ch = client.bottom - client.top;

  Surface32 surf;
  if (!surf.create(hdc, cw, ch)) {
    EndPaint(window, &ps);
    return;
  }
  surf.clear(kBgColor);
  SetBkMode(surf.dc, TRANSPARENT);

  // 1. Top Obinyx Labs Branded Header (crest + wordmark + v1.0.0 pill)
  drawObinyxCrest(surf, static_cast<float>(scale(16, data.dpi)),
                  static_cast<float>(scale(13, data.dpi)),
                  static_cast<float>(scale(38, data.dpi)));

  if (data.overlineFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.overlineFont);
    SetTextColor(surf.dc, kAccentHover);
    RECT r{scale(64, data.dpi), scale(13, data.dpi), scale(320, data.dpi), scale(28, data.dpi)};
    DrawTextW(surf.dc, L"OBINYX LABS", -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(surf.dc, of);
  }
  if (data.titleFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.titleFont);
    SetTextColor(surf.dc, kTextPrimary);
    RECT r{scale(64, data.dpi), scale(27, data.dpi), scale(220, data.dpi), scale(52, data.dpi)};
    DrawTextW(surf.dc, L"USB Display", -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(surf.dc, of);
  }
  // Nightshade + Amethyst version pill
  surf.fillRoundedRect(static_cast<float>(scale(186, data.dpi)),
                       static_cast<float>(scale(31, data.dpi)),
                       static_cast<float>(scale(58, data.dpi)),
                       static_cast<float>(scale(19, data.dpi)),
                       static_cast<float>(scale(5, data.dpi)),
                       kNightshadeColor, kNightshadeColor, false, kAccentAmethyst, 0.95f, 1.f);
  if (data.overlineFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.overlineFont);
    SetTextColor(surf.dc, kAccentHighlight);
    RECT r{scale(186, data.dpi), scale(31, data.dpi), scale(244, data.dpi), scale(50, data.dpi)};
    const std::wstring ver = L"V" + toWide(USB_DISPLAY_VERSION);
    DrawTextW(surf.dc, ver.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(surf.dc, of);
  }

  // 2. Hero Depth Panel (Signature Onyx #25283D -> Nightshade #2F1847 Diagonal Gradient)
  surf.fillRoundedRect(static_cast<float>(scale(16, data.dpi)),
                       static_cast<float>(scale(64, data.dpi)),
                       static_cast<float>(scale(636, data.dpi)),
                       static_cast<float>(scale(136, data.dpi)),
                       static_cast<float>(scale(12, data.dpi)),
                       kCardColor, kNightshadeColor, true, kDepthBorderColor, 1.f, 1.f);

  const bool streaming = data.state && data.state->isStreaming();
  const bool connected = streaming && data.state->isConnected();
  const COLORREF statusColor = !streaming ? kStatusRed : (connected ? kStatusGreen : kStatusAmber);
  const wchar_t* badgeLabel = !streaming ? L"STOPPED" : (connected ? L"STREAMING" : L"WAITING");

  // Status badge pill inside Hero top-left
  surf.fillRoundedRect(static_cast<float>(scale(30, data.dpi)),
                       static_cast<float>(scale(77, data.dpi)),
                       static_cast<float>(scale(102, data.dpi)),
                       static_cast<float>(scale(22, data.dpi)),
                       static_cast<float>(scale(6, data.dpi)),
                       kBgColor, kBgColor, false, statusColor, 0.75f, 1.f);
  surf.fillCircle(static_cast<float>(scale(43, data.dpi)),
                  static_cast<float>(scale(88, data.dpi)),
                  static_cast<float>(scale(6, data.dpi)), statusColor, 0.22f);
  surf.fillCircle(static_cast<float>(scale(43, data.dpi)),
                  static_cast<float>(scale(88, data.dpi)),
                  scaleF(3.5f, data.dpi), statusColor, 1.f);
  if (data.overlineFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.overlineFont);
    SetTextColor(surf.dc, statusColor);
    RECT r{scale(52, data.dpi), scale(77, data.dpi), scale(128, data.dpi), scale(99, data.dpi)};
    DrawTextW(surf.dc, badgeLabel, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(surf.dc, of);
  }
  if (data.font) {
    HGDIOBJ of = SelectObject(surf.dc, data.font);
    SetTextColor(surf.dc, kTextMuted);
    RECT r{scale(142, data.dpi), scale(77, data.dpi), scale(420, data.dpi), scale(99, data.dpi)};
    DrawTextW(surf.dc, data.heroSpecText.c_str(), -1, &r,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(surf.dc, of);
  }
  // Big live Consolas readout (FPS / Mbps)
  if (data.heroMetricFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.heroMetricFont);
    SetTextColor(surf.dc, kTextPrimary);
    RECT r{scale(30, data.dpi), scale(104, data.dpi), scale(390, data.dpi), scale(142, data.dpi)};
    DrawTextW(surf.dc, data.heroPrimaryText.c_str(), -1, &r,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(surf.dc, of);
  }
  // Right-aligned live RTT / drops + LAN Target
  if (data.monoBoldFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.monoBoldFont);
    SetTextColor(surf.dc, kTextPrimary);
    RECT r{scale(392, data.dpi), scale(103, data.dpi), scale(638, data.dpi), scale(123, data.dpi)};
    DrawTextW(surf.dc, data.heroRttText.c_str(), -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(surf.dc, of);
  }
  if (data.monoFont) {
    HGDIOBJ of = SelectObject(surf.dc, data.monoFont);
    SetTextColor(surf.dc, kTextMuted);
    RECT r{scale(360, data.dpi), scale(124, data.dpi), scale(638, data.dpi), scale(142, data.dpi)};
    DrawTextW(surf.dc, data.heroLanText.c_str(), -1, &r,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(surf.dc, of);
  }

  // 3. Standard Onyx Cards
  auto drawOnyxCard = [&](int x, int y, int w, int h, const wchar_t* overline) {
    surf.fillRoundedRect(static_cast<float>(scale(x, data.dpi)),
                         static_cast<float>(scale(y, data.dpi)),
                         static_cast<float>(scale(w, data.dpi)),
                         static_cast<float>(scale(h, data.dpi)),
                         static_cast<float>(scale(11, data.dpi)),
                         kCardColor, kCardColor, false, kCardBorderColor, 1.f, 1.f);
    if (overline && data.overlineFont) {
      HGDIOBJ of = SelectObject(surf.dc, data.overlineFont);
      SetTextColor(surf.dc, kAccentHover);
      RECT tr{scale(x + 14, data.dpi), scale(y + 10, data.dpi), scale(x + w - 80, data.dpi),
              scale(y + 28, data.dpi)};
      DrawTextW(surf.dc, overline, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      SelectObject(surf.dc, of);
    }
  };

  drawOnyxCard(16, 210, 636, 212, L"01 // DISPLAY & STREAM SETTINGS");
  drawOnyxCard(16, 474, 636, 250, L"02 // ACTIVITY LOG");

  // Crisp subtle Obsidian frame around the monospace Activity Log box
  surf.fillRoundedRect(static_cast<float>(scale(26, data.dpi)),
                       static_cast<float>(scale(506, data.dpi)),
                       static_cast<float>(scale(616, data.dpi)),
                       static_cast<float>(scale(206, data.dpi)),
                       static_cast<float>(scale(7, data.dpi)),
                       kInputBgColor, kInputBgColor, false, kInputBorderColor, 0.7f, 1.f);

  BitBlt(hdc, 0, 0, cw, ch, surf.dc, 0, 0, SRCCOPY);
  EndPaint(window, &ps);
}

void updateControls(HWND window, WindowData& data) {
  const std::string notice = data.state->consumeHostNotice();
  if (!notice.empty()) {
    appendActivityLog(data, toWide(notice));
  }
  const auto logs = data.state->drainLogs();
  for (const auto& entry : logs) {
    appendActivityLog(data, toWide(entry));
  }

  const bool streaming = data.state->isStreaming();
  const bool connected = streaming && data.state->isConnected();
  const int statusKind = !streaming ? 0 : (connected ? 2 : 1);

  EnableWindow(data.start, streaming ? FALSE : TRUE);
  EnableWindow(data.stop, streaming ? TRUE : FALSE);

  const std::string enc = data.state->activeEncoder();
  const std::wstring encW = enc.empty() ? L"Encoder initializing..." : toWide(enc);
  const std::wstring modeW =
      (data.activeConfig.bindAddress != "127.0.0.1") ? L"USB + LAN" : L"USB Loopback";
  const std::wstring nextSpec = encW + L"  \u2022  " + modeW;

  const StreamTelemetry telemetry = data.state->telemetry();
  wchar_t primaryBuf[96]{};
  wchar_t rttBuf[96]{};
  if (!streaming) {
    std::swprintf(primaryBuf, std::size(primaryBuf), L"STREAM PAUSED");
    std::swprintf(rttBuf, std::size(rttBuf), L"RTT -- ms  |  0 dropped");
  } else if (connected) {
    std::swprintf(primaryBuf, std::size(primaryBuf), L"%.1f FPS  \u2022  %.1f Mbps", telemetry.fps,
                  telemetry.bitrateKbps / 1000.0);
    std::swprintf(rttBuf, std::size(rttBuf), L"RTT %.1f ms  |  %llu dropped", telemetry.rttMs,
                  static_cast<unsigned long long>(telemetry.framesDropped));
  } else {
    std::swprintf(primaryBuf, std::size(primaryBuf), L"WAITING FOR TABLET");
    std::swprintf(rttBuf, std::size(rttBuf), L"Port %d  |  Plug in USB",
                  data.state->activePort());
  }

  const std::wstring nextPrimary(primaryBuf);
  const std::wstring nextRtt(rttBuf);
  if (statusKind != data.heroStatusKind || nextPrimary != data.heroPrimaryText ||
      nextSpec != data.heroSpecText || nextRtt != data.heroRttText) {
    data.heroStatusKind = statusKind;
    data.heroPrimaryText = nextPrimary;
    data.heroSpecText = nextSpec;
    data.heroRttText = nextRtt;
    RECT heroRc{scale(16, data.dpi), scale(64, data.dpi), scale(652, data.dpi),
                scale(152, data.dpi)};
    InvalidateRect(window, &heroRc, FALSE);
  }
}

void createControls(HWND window, WindowData& data) {
  data.allControls.clear();
  data.mutedLabels.clear();
  destroyFonts(data);
  data.font = createFont(data.dpi, 9, FW_NORMAL, L"Segoe UI");
  data.boldFont = createFont(data.dpi, 9, FW_SEMIBOLD, L"Segoe UI");
  data.titleFont = createFont(data.dpi, 14, FW_BOLD, L"Segoe UI");
  data.heroMetricFont = createFont(data.dpi, 17, FW_BOLD, L"Consolas");
  data.overlineFont = createFont(data.dpi, 8, FW_BOLD, L"Consolas");
  data.monoFont = createFont(data.dpi, 8, FW_NORMAL, L"Consolas");
  data.monoBoldFont = createFont(data.dpi, 9, FW_SEMIBOLD, L"Consolas");
  data.heroLanText = L"LAN " + detectLanIpv4Summary(data.config.port);

  // Header right button
  data.hideTray = addButton(data, window, L"Minimize to Tray", 522, 18, 130, 28, kHideTrayId);

  // Hero Depth Panel bottom action buttons (y = 152..188)
  data.start = addButton(data, window, L"\u25B6  Start Stream", 30, 152, 206, 35, kStartId);
  data.stop = addButton(data, window, L"\u25A0  Stop Stream", 244, 152, 162, 35, kStopId);
  data.save = addButton(data, window, L"Apply && Save", 414, 152, 224, 35, kSaveId);

  // Card 1: 01 // DISPLAY & STREAM SETTINGS (y = 210..422)
  addLabel(data, window, L"Display", 30, 242, 92);
  data.display = addControl(data, window, L"COMBOBOX", L"",
                            CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP,
                            128, 242, 342, 180, kDisplayId);
  data.refreshDisplays = addButton(data, window, L"Refresh", 478, 241, 74, 26, kRefreshDisplaysId);
  data.displaySettings = addButton(data, window, L"Display...", 558, 241, 80, 26, kDisplaySettingsId);

  addLabel(data, window, L"Resolution", 30, 278, 92);
  data.width = addControl(data, window, L"EDIT", L"",
                          WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                          128, 278, 78, 24, kWidthId);
  addLabel(data, window, L"\u00D7", 212, 278, 12);
  data.height = addControl(data, window, L"EDIT", L"",
                           WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                           228, 278, 78, 24, kHeightId);
  data.matchTablet = addCheckbox(data, window, L"Match Tablet Size", 322, 278, 152, 24, kMatchTabletId);
  addLabel(data, window, L"FPS", 490, 278, 36);
  data.fps = addControl(data, window, L"EDIT", L"",
                        WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                        530, 278, 108, 24, kFpsId);

  addLabel(data, window, L"Port", 30, 314, 92);
  data.port = addControl(data, window, L"EDIT", L"",
                         WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                         128, 314, 92, 24, kPortId);
  addLabel(data, window, L"Bitrate (kbps)", 236, 314, 84);
  data.bitrate = addControl(data, window, L"EDIT", L"",
                            WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                            324, 314, 98, 24, kBitrateId);
  addLabel(data, window, L"Codec", 438, 314, 46);
  data.codec = addControl(data, window, L"COMBOBOX", L"",
                          CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                          490, 314, 148, 120, kCodecId);
  SendMessageW(data.codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"h264"));
  SendMessageW(data.codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"hevc"));

  addLabel(data, window, L"Encoder", 30, 350, 92);
  data.encoder = addControl(data, window, L"COMBOBOX", L"",
                            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                            128, 350, 118, 160, kEncoderId);
  for (const wchar_t* opt : kEncoderOptions) {
    SendMessageW(data.encoder, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt));
  }
  data.audioEnabled = addCheckbox(data, window, L"Stream PC Audio", 264, 350, 138, 24, kAudioId);
  data.lanMode = addCheckbox(data, window, L"Allow LAN / Wi-Fi", 414, 350, 152, 24, kLanModeId);

  data.autoStart = addCheckbox(data, window, L"Start with Windows (in tray)",
                               128, 386, 256, 24, kAutoStartId);
  data.moveWindowsOnStop = addCheckbox(data, window, L"Return apps to primary on stop",
                                       396, 386, 242, 24, kMoveWindowsOnStopId);

  // Quick utility bar (y = 432..464)
  data.adbCheck = addButton(data, window, L"Run ADB Check", 16, 432, 206, 32, kAdbId);
  data.viewer = addButton(data, window, L"Launch Android Viewer", 231, 432, 206, 32, kViewerId);
  data.copyToken = addButton(data, window, L"Copy Pairing Token", 446, 432, 206, 32, kCopyTokenId);

  // Card 2: 02 // ACTIVITY LOG (y = 474..724)
  data.clearLog = addButton(data, window, L"Clear", 582, 480, 58, 22, kClearLogId);
  data.status = addControl(data, window, L"EDIT", L"Ready.",
                           WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                           30, 510, 608, 198);
  if (data.monoFont) {
    SendMessageW(data.status, WM_SETFONT, reinterpret_cast<WPARAM>(data.monoFont), TRUE);
  }

  populateDisplays(data, false);
  setText(data.width, std::to_wstring(data.config.width));
  setText(data.height, std::to_wstring(data.config.height));
  setText(data.port, std::to_wstring(data.config.port));
  setText(data.bitrate, std::to_wstring(data.config.bitrateKbps));
  setText(data.fps, std::to_wstring(data.config.fps));
  SendMessageW(data.codec, CB_SETCURSEL, data.config.codec == "hevc" ? 1 : 0, 0);

  int encIndex = 0;
  for (std::size_t i = 0; i < std::size(kEncoderValues); ++i) {
    if (data.config.encoder == kEncoderValues[i]) {
      encIndex = static_cast<int>(i);
      break;
    }
  }
  SendMessageW(data.encoder, CB_SETCURSEL, encIndex, 0);
  SendMessageW(data.audioEnabled, BM_SETCHECK,
               data.config.audioEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(data.lanMode, BM_SETCHECK,
               data.config.bindAddress != "127.0.0.1" ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(data.matchTablet, BM_SETCHECK,
               data.config.matchTabletMode ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(data.moveWindowsOnStop, BM_SETCHECK,
               data.config.moveWindowsOnStop ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(data.autoStart, BM_SETCHECK,
               isAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
}

void rebuildForDpi(HWND window, WindowData& data, UINT newDpi) {
  StreamConfig snapshot = data.config;
  std::wstring ignoreError;
  readControls(data, snapshot, ignoreError);
  data.hoveredButton = nullptr;
  for (HWND ctrl : data.allControls) {
    if (ctrl) DestroyWindow(ctrl);
  }
  data.allControls.clear();
  data.dpi = newDpi;
  data.config = snapshot;
  createControls(window, data);
  renderActivityLog(data);
  updateControls(window, data);
  EnableWindow(data.adbCheck, data.adbRunning ? FALSE : TRUE);
  EnableWindow(data.viewer, data.viewerRunning ? FALSE : TRUE);
  InvalidateRect(window, nullptr, TRUE);
}

void handleCommand(HWND window, WindowData& data, int id) {
  if (id == kRefreshDisplaysId) {
    populateDisplays(data, true);
    setStatus(data, L"Refreshed display list.");
    return;
  }
  if (id == kDisplaySettingsId) {
    ShellExecuteW(window, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
    setStatus(data, L"Opened Windows Display Settings.");
    return;
  }
  if (id == kCopyTokenId) {
    if (data.pairingTokenHex.empty()) {
      setStatus(data, L"Pairing token is not available.");
      return;
    }
    if (copyTextToClipboard(window, toWide(data.pairingTokenHex))) {
      const std::wstring prefix = toWide(data.pairingTokenHex.substr(0, 4));
      setStatus(data, L"Copied pairing token (" + prefix + L"...) to clipboard.");
    } else {
      setStatus(data, L"Could not copy pairing token to clipboard.");
    }
    return;
  }
  if (id == kAutoStartId) {
    const bool enable = SendMessageW(data.autoStart, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (setAutoStartEnabled(enable)) {
      setStatus(data, enable ? L"Enabled Start with Windows (minimized to tray)."
                             : L"Disabled Start with Windows.");
    } else {
      SendMessageW(data.autoStart, BM_SETCHECK, enable ? BST_UNCHECKED : BST_CHECKED, 0);
      setStatus(data, L"Could not update Windows startup setting.");
    }
    return;
  }
  if (id == kMoveWindowsOnStopId) {
    const bool enable =
        SendMessageW(data.moveWindowsOnStop, BM_GETCHECK, 0, 0) == BST_CHECKED;
    data.config.moveWindowsOnStop = enable;
    data.activeConfig.moveWindowsOnStop = enable;
    if (data.state) data.state->setMoveWindowsOnStop(enable);
    setStatus(data, enable ? L"Enabled returning virtual-display apps to primary monitor on stop/disconnect."
                           : L"Disabled returning virtual-display apps to primary monitor on stop/disconnect.");
    return;
  }
  if (id == kClearLogId) {
    data.logLines.clear();
    setText(data.status, L"");
    return;
  }
  if (id == kHideTrayId) {
    addTrayIcon(window, data);
    ShowWindow(window, SW_HIDE);
    return;
  }
  if (id == static_cast<int>(kTrayShowId)) {
    restoreFromTray(window);
    return;
  }
  if (id == static_cast<int>(kTrayExitId)) {
    PostMessageW(window, WM_CLOSE, 0, 0);
    return;
  }

  if (id == kStartId || id == static_cast<int>(kTrayStartId)) {
    StreamConfig current;
    std::wstring error;
    if (!readControls(data, current, error)) {
      setStatus(data, error);
      return;
    }
    data.config = current;
    data.activeConfig = current;
    data.heroLanText = L"LAN " + detectLanIpv4Summary(current.port);
    RECT heroRc{scale(16, data.dpi), scale(64, data.dpi), scale(652, data.dpi),
                scale(152, data.dpi)};
    InvalidateRect(window, &heroRc, FALSE);
    data.state->requestApply(current);
    data.state->requestStart();
    setStatus(data, L"Starting stream with current settings...");
  } else if (id == kStopId || id == static_cast<int>(kTrayStopId)) {
    data.state->requestStop();
    setStatus(data, L"Stopping stream and disconnecting viewer...");
  } else if (id == kSaveId) {
    StreamConfig current;
    std::wstring error;
    if (!readControls(data, current, error)) {
      setStatus(data, error);
      return;
    }
    data.config = current;
    data.activeConfig = current;
    data.heroLanText = L"LAN " + detectLanIpv4Summary(current.port);
    RECT heroRc{scale(16, data.dpi), scale(64, data.dpi), scale(652, data.dpi),
                scale(152, data.dpi)};
    InvalidateRect(window, &heroRc, FALSE);
    data.state->requestApply(current);
    setStatus(data, L"Applying settings live and saving config.ini...");
    const std::string path = data.configPath;
    HWND target = window;
    if (!startBackground([path, current, target] {
      std::lock_guard<std::mutex> lock(configFileMutex);
      std::string writeError;
      const bool ok = writeStreamConfig(path, current, writeError);
      PostMessageW(target, kSaveResult, ok ? TRUE : FALSE, 0);
    })) {
      setStatus(data, L"Could not start config save task.");
    }
  } else if (id == kAdbId || id == kViewerId) {
    bool& running = id == kAdbId ? data.adbRunning : data.viewerRunning;
    HWND button = id == kAdbId ? data.adbCheck : data.viewer;
    if (running) {
      setStatus(data, id == kAdbId ? L"ADB check is already running."
                                   : L"Android viewer launch is already running.");
      return;
    }

    StreamConfig current;
    std::wstring error;
    if (!readControls(data, current, error)) {
      setStatus(data, error);
      return;
    }
    const std::string configPathUtf8 = data.configPath;
    const StreamConfig activeConfig = data.activeConfig;
    HWND target = window;
    const int port = data.state->activePort();
    const std::shared_ptr<ScriptResultQueue> results = data.scriptResults;
    setStatus(data, id == kAdbId ? L"Starting ADB check..." : L"Launching Android viewer...");
    if (!startBackground([configPathUtf8, activeConfig, port, target, results, id] {
      std::unique_ptr<ScriptCompletion> completion;
      try {
        const std::wstring script = findScript(id == kAdbId ? L"adb_check.ps1" : L"run.ps1");
        const std::wstring configPath = resolveFromExecutable(toWide(configPathUtf8));
        const std::string resolvedConfigPath = toUtf8(configPath);
        std::wstring arguments;
        bool prepared = true;
        if (id == kAdbId) {
          arguments = L" -Port " + std::to_wstring(port);
        } else {
          std::lock_guard<std::mutex> lock(configFileMutex);
          if (!isFile(configPath)) {
            std::string writeError;
            prepared = writeStreamConfig(resolvedConfigPath, activeConfig, writeError);
          }
        }
        if (id != kAdbId) {
          arguments = L" -ViewerOnly -Config " + quote(configPath) +
                      L" -Port " + std::to_wstring(port);
        }
        if (prepared) {
          completion = std::make_unique<ScriptCompletion>(
              runPowerShell(id, script, arguments));
        } else {
          completion = std::make_unique<ScriptCompletion>();
          completion->scriptId = id;
          completion->exitCode = ERROR_WRITE_FAULT;
          completion->output = "Could not prepare config.ini for the viewer script.";
        }
      } catch (...) {
        completion = std::make_unique<ScriptCompletion>();
        completion->scriptId = id;
        completion->exitCode = ERROR_GEN_FAILURE;
        completion->output = "Unexpected error while running the PowerShell script.";
      }
      const DWORD exitCode = completion->exitCode;
      {
        std::lock_guard<std::mutex> lock(results->mutex);
        if (id == kAdbId) {
          results->adb = std::move(*completion);
        } else {
          results->viewer = std::move(*completion);
        }
      }
      PostMessageW(target, kScriptResult, static_cast<WPARAM>(id),
                   static_cast<LPARAM>(exitCode));
    })) {
      setStatus(data, L"Could not start script task.");
      return;
    }
    running = true;
    EnableWindow(button, FALSE);
  }
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
  WindowData* data = reinterpret_cast<WindowData*>(
      GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
    data = static_cast<WindowData*>(create->lpCreateParams);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
  }
  if (!data) return DefWindowProcW(window, message, wParam, lParam);

  switch (message) {
    case WM_CREATE: {
      const UINT dpi = GetDpiForWindow(window);
      data->dpi = dpi ? dpi : 96;
      data->bgBrush = CreateSolidBrush(kBgColor);
      data->cardBrush = CreateSolidBrush(kCardColor);
      data->inputBrush = CreateSolidBrush(kInputBgColor);
      applyDarkTitleBar(window);
      data->appIcon = createAppIcon();
      if (data->appIcon) {
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(data->appIcon));
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(data->appIcon));
      }
      createControls(window, *data);
      addTrayIcon(window, *data);
      SetTimer(window, kTimerId, kTimerPeriodMs, nullptr);
      updateControls(window, *data);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      paintChrome(window, *data);
      return 0;
    case WM_DRAWITEM:
      drawOwnerButton(*data, reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
      return TRUE;
    case WM_CTLCOLORSTATIC: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      HWND ctrl = reinterpret_cast<HWND>(lParam);
      if (ctrl == data->status) {
        SetTextColor(hdc, RGB(224, 226, 236));
        SetBkColor(hdc, kInputBgColor);
        return reinterpret_cast<LRESULT>(data->inputBrush);
      }
      const bool isMuted =
          std::find(data->mutedLabels.begin(), data->mutedLabels.end(), ctrl) !=
          data->mutedLabels.end();
      SetTextColor(hdc, isMuted ? kTextMuted : kTextPrimary);
      SetBkColor(hdc, kCardColor);
      return reinterpret_cast<LRESULT>(data->cardBrush);
    }
    case WM_CTLCOLORBTN: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetTextColor(hdc, kTextPrimary);
      SetBkColor(hdc, kCardColor);
      return reinterpret_cast<LRESULT>(data->cardBrush);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
      HDC hdc = reinterpret_cast<HDC>(wParam);
      SetTextColor(hdc, kTextPrimary);
      SetBkColor(hdc, kInputBgColor);
      return reinterpret_cast<LRESULT>(data->inputBrush);
    }
    case WM_SIZE:
      break;
    case kTrayIconMsg:
      if (lParam == WM_LBUTTONDBLCLK) {
        restoreFromTray(window);
        return 0;
      }
      if (lParam == WM_RBUTTONUP) {
        showTrayMenu(window, *data);
        return 0;
      }
      return 0;
    case WM_DPICHANGED: {
      const UINT newDpi = HIWORD(wParam);
      const auto* suggested = reinterpret_cast<const RECT*>(lParam);
      if (suggested) {
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
      }
      if (newDpi && newDpi != data->dpi) {
        rebuildForDpi(window, *data, newDpi);
      }
      return 0;
    }
    case WM_COMMAND:
      if (HIWORD(wParam) == BN_CLICKED || lParam == 0) {
        handleCommand(window, *data, LOWORD(wParam));
        return 0;
      }
      break;
    case WM_TIMER:
      if (wParam == kTimerId) {
        if (!data->processRunning->load(std::memory_order_acquire)) {
          PostMessageW(window, WM_CLOSE, 0, 0);
        } else {
          updateControls(window, *data);
        }
        return 0;
      }
      break;
    case kSaveResult:
      setStatus(*data, wParam ? L"Settings applied live and saved to config.ini."
                              : L"Settings applied live, but could not save config.ini.");
      return 0;
    case kScriptResult: {
      const int scriptId = static_cast<int>(wParam);
      std::optional<ScriptCompletion> completion;
      {
        std::lock_guard<std::mutex> lock(data->scriptResults->mutex);
        std::optional<ScriptCompletion>& queued =
            scriptId == kAdbId ? data->scriptResults->adb : data->scriptResults->viewer;
        if (queued) {
          completion = std::move(queued);
          queued.reset();
        }
      }
      if (!completion) return 0;
      completion->exitCode = static_cast<DWORD>(lParam);
      const bool adb = scriptId == kAdbId;
      if (adb) {
        data->adbRunning = false;
        EnableWindow(data->adbCheck, TRUE);
      } else {
        data->viewerRunning = false;
        EnableWindow(data->viewer, TRUE);
      }

      std::wstring status = adb ? L"ADB check exited with code "
                                : L"Android viewer script exited with code ";
      status += std::to_wstring(completion->exitCode);
      if (completion->launchError != ERROR_SUCCESS) {
        status += L" (launch/read error ";
        status += std::to_wstring(completion->launchError);
        status += L")";
      }
      std::wstring output = toWide(completion->output);
      if (!output.empty()) {
        status += L"\r\n";
        status += output;
      }
      setStatus(*data, status);
      return 0;
    }
    case WM_CLOSE:
      data->state->requestStop();
      data->processRunning->store(false, std::memory_order_release);
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      KillTimer(window, kTimerId);
      removeTrayIcon(window, *data);
      destroyFonts(*data);
      if (data->bgBrush) { DeleteObject(data->bgBrush); data->bgBrush = nullptr; }
      if (data->cardBrush) { DeleteObject(data->cardBrush); data->cardBrush = nullptr; }
      if (data->inputBrush) { DeleteObject(data->inputBrush); data->inputBrush = nullptr; }
      if (data->appIcon) {
        DestroyIcon(data->appIcon);
        data->appIcon = nullptr;
      }
      data->state->requestStop();
      data->processRunning->store(false, std::memory_order_release);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

bool focusExistingWindow() {
  HWND existing = FindWindowW(kWindowClass, nullptr);
  if (!existing) return false;
  restoreFromTray(existing);
  return true;
}

int run(const std::string& configPath, StreamConfig config, HostControlState& state,
        std::atomic<bool>& processRunning, const std::string& pairingTokenHex,
        bool startMinimized) {
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW windowClass{};
  windowClass.cbSize = sizeof(windowClass);
  windowClass.hInstance = instance;
  windowClass.lpfnWndProc = windowProc;
  windowClass.lpszClassName = kWindowClass;
  windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
  windowClass.hbrBackground = nullptr;
  if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    processRunning.store(false, std::memory_order_release);
    return 1;
  }

  WindowData data;
  data.configPath = configPath;
  data.pairingTokenHex = pairingTokenHex;
  data.config = std::move(config);
  data.activeConfig = data.config;
  data.state = &state;
  data.processRunning = &processRunning;

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
  const UINT systemDpi = GetDpiForSystem();
  RECT rect{0, 0, scale(kBaseClientWidth, systemDpi), scale(kBaseClientHeight, systemDpi)};
  AdjustWindowRectExForDpi(&rect, style, FALSE, 0, systemDpi);

  const std::wstring windowTitle = L"USB Display Stream Control v" + toWide(USB_DISPLAY_VERSION);
  HWND window = CreateWindowExW(
      0, kWindowClass, windowTitle.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
      rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, &data);
  if (!window) {
    processRunning.store(false, std::memory_order_release);
    return 1;
  }

  // Re-adjust outer size if created on a monitor whose DPI differs from the system DPI.
  const UINT actualDpi = GetDpiForWindow(window);
  if (actualDpi && actualDpi != systemDpi) {
    RECT actualRect{0, 0, scale(kBaseClientWidth, actualDpi), scale(kBaseClientHeight, actualDpi)};
    AdjustWindowRectExForDpi(&actualRect, style, FALSE, 0, actualDpi);
    SetWindowPos(window, nullptr, 0, 0, actualRect.right - actualRect.left,
                 actualRect.bottom - actualRect.top, SWP_NOMOVE | SWP_NOZORDER);
  }

  if (startMinimized && data.trayAdded) {
    ShowWindow(window, SW_HIDE);
  } else {
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
  }

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageW(window, &message)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
  return static_cast<int>(message.wParam);
}

}  // namespace gui_win32
