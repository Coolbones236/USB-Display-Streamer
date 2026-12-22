#include "gui_win32.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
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

constexpr UINT kTrayShowId = 2001;
constexpr UINT kTrayStartId = 2002;
constexpr UINT kTrayStopId = 2003;
constexpr UINT kTrayExitId = 2004;

constexpr int kBaseClientWidth = 620;
constexpr int kBaseClientHeight = 585;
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
  StreamConfig config;
  StreamConfig activeConfig;
  HostControlState* state = nullptr;
  std::atomic<bool>* processRunning = nullptr;
  UINT dpi = 96;
  HFONT font = nullptr;
  bool trayAdded = false;
  HWND display = nullptr;
  HWND refreshDisplays = nullptr;
  HWND width = nullptr;
  HWND height = nullptr;
  HWND port = nullptr;
  HWND bitrate = nullptr;
  HWND fps = nullptr;
  HWND codec = nullptr;
  HWND encoder = nullptr;
  HWND lanMode = nullptr;
  HWND audioEnabled = nullptr;
  HWND start = nullptr;
  HWND stop = nullptr;
  HWND save = nullptr;
  HWND adbCheck = nullptr;
  HWND viewer = nullptr;
  HWND hideTray = nullptr;
  HWND status = nullptr;
  HWND connection = nullptr;
  HWND encoderValue = nullptr;
  HWND fpsValue = nullptr;
  HWND bitrateValue = nullptr;
  HWND rttValue = nullptr;
  HWND droppedValue = nullptr;
  std::vector<HWND> allControls;
  std::deque<std::wstring> logLines;
  bool adbRunning = false;
  bool viewerRunning = false;
  std::shared_ptr<ScriptResultQueue> scriptResults =
      std::make_shared<ScriptResultQueue>();
};

int scale(int value, UINT dpi) {
  return MulDiv(value, static_cast<int>(dpi), 96);
}

HFONT createUiFont(UINT dpi) {
  return CreateFontW(-MulDiv(9, static_cast<int>(dpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                     FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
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

void addLabel(WindowData& data, HWND parent, const wchar_t* text, int x, int y, int width = 140) {
  addControl(data, parent, L"STATIC", text, SS_LEFT | SS_CENTERIMAGE, x, y, width, 24);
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

void addTrayIcon(HWND window, WindowData& data) {
  if (data.trayAdded) return;
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = window;
  nid.uID = kTrayIconId;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  nid.uCallbackMessage = kTrayIconMsg;
  nid.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));  // IDI_APPLICATION
  wcscpy_s(nid.szTip, L"USB Display Streamer");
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

void updateControls(WindowData& data) {
  const std::string notice = data.state->consumeHostNotice();
  if (!notice.empty()) {
    appendActivityLog(data, toWide(notice));
  }
  const auto logs = data.state->drainLogs();
  for (const auto& entry : logs) {
    appendActivityLog(data, toWide(entry));
  }

  const bool streaming = data.state->isStreaming();
  EnableWindow(data.start, streaming ? FALSE : TRUE);
  EnableWindow(data.stop, streaming ? TRUE : FALSE);

  if (!streaming) {
    setText(data.connection, L"Stopped");
  } else if (data.state->isConnected()) {
    setText(data.connection, L"Streaming - viewer connected");
  } else {
    setText(data.connection, L"Streaming - waiting for viewer");
  }

  const std::string enc = data.state->activeEncoder();
  setText(data.encoderValue, enc.empty() ? L"--" : toWide(enc));

  const StreamTelemetry telemetry = data.state->telemetry();
  wchar_t value[64]{};
  if (!streaming) {
    setText(data.fpsValue, L"-- fps");
    setText(data.bitrateValue, L"-- Mbps");
    setText(data.rttValue, L"-- ms");
    setText(data.droppedValue, L"0");
    return;
  }
  std::swprintf(value, std::size(value), L"%.1f fps", telemetry.fps);
  setText(data.fpsValue, value);
  std::swprintf(value, std::size(value), L"%.1f Mbps", telemetry.bitrateKbps / 1000.0);
  setText(data.bitrateValue, value);
  if (data.state->isConnected()) {
    std::swprintf(value, std::size(value), L"%.1f ms", telemetry.rttMs);
    setText(data.rttValue, value);
  } else {
    setText(data.rttValue, L"-- ms");
  }
  std::swprintf(value, std::size(value), L"%llu",
                static_cast<unsigned long long>(telemetry.framesDropped));
  setText(data.droppedValue, value);
}

void createControls(HWND window, WindowData& data) {
  data.allControls.clear();
  if (data.font) {
    DeleteObject(data.font);
    data.font = nullptr;
  }
  data.font = createUiFont(data.dpi);

  addLabel(data, window, L"Display", 24, 20, 130);
  data.display = addControl(data, window, L"COMBOBOX", L"",
                            CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP,
                            164, 20, 346, 180, kDisplayId);
  data.refreshDisplays = addControl(data, window, L"BUTTON", L"Refresh",
                                    BS_PUSHBUTTON | WS_TABSTOP,
                                    518, 19, 78, 26, kRefreshDisplaysId);

  addLabel(data, window, L"Resolution (W x H)", 24, 54, 130);
  data.width = addControl(data, window, L"EDIT", L"",
                          WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                          164, 54, 92, 24, kWidthId);
  addLabel(data, window, L"x", 262, 54, 16);
  data.height = addControl(data, window, L"EDIT", L"",
                           WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                           280, 54, 92, 24, kHeightId);

  addLabel(data, window, L"Port", 24, 88, 130);
  data.port = addControl(data, window, L"EDIT", L"",
                         WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                         164, 88, 110, 24, kPortId);
  addLabel(data, window, L"Bitrate (kbps)", 296, 88, 100);
  data.bitrate = addControl(data, window, L"EDIT", L"",
                            WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                            404, 88, 106, 24, kBitrateId);

  addLabel(data, window, L"Frame rate (FPS)", 24, 122, 130);
  data.fps = addControl(data, window, L"EDIT", L"",
                        WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                        164, 122, 110, 24, kFpsId);
  addLabel(data, window, L"Codec", 296, 122, 100);
  data.codec = addControl(data, window, L"COMBOBOX", L"",
                          CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                          404, 122, 106, 120, kCodecId);
  SendMessageW(data.codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"h264"));
  SendMessageW(data.codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"hevc"));

  addLabel(data, window, L"Encoder", 24, 156, 130);
  data.encoder = addControl(data, window, L"COMBOBOX", L"",
                            CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                            164, 156, 110, 160, kEncoderId);
  for (const wchar_t* opt : kEncoderOptions) {
    SendMessageW(data.encoder, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(opt));
  }
  data.audioEnabled = addControl(data, window, L"BUTTON", L"Stream PC Audio",
                                 BS_AUTOCHECKBOX | WS_TABSTOP,
                                 296, 156, 145, 24, kAudioId);
  data.lanMode = addControl(data, window, L"BUTTON", L"Allow LAN / Wi-Fi",
                            BS_AUTOCHECKBOX | WS_TABSTOP,
                            450, 156, 146, 24, kLanModeId);

  data.start = addControl(data, window, L"BUTTON", L"Start Stream",
                          BS_PUSHBUTTON | WS_TABSTOP,
                          24, 198, 124, 32, kStartId);
  data.stop = addControl(data, window, L"BUTTON", L"Stop Stream",
                         BS_PUSHBUTTON | WS_TABSTOP,
                         156, 198, 124, 32, kStopId);
  data.save = addControl(data, window, L"BUTTON", L"Apply && Save",
                         BS_PUSHBUTTON | WS_TABSTOP,
                         288, 198, 140, 32, kSaveId);
  data.hideTray = addControl(data, window, L"BUTTON", L"Minimize to Tray",
                             BS_PUSHBUTTON | WS_TABSTOP,
                             436, 198, 160, 32, kHideTrayId);

  data.adbCheck = addControl(data, window, L"BUTTON", L"Run ADB Check",
                             BS_PUSHBUTTON | WS_TABSTOP,
                             24, 240, 180, 32, kAdbId);
  data.viewer = addControl(data, window, L"BUTTON", L"Launch Android Viewer",
                           BS_PUSHBUTTON | WS_TABSTOP,
                           212, 240, 216, 32, kViewerId);

  addLabel(data, window, L"Status", 24, 286, 90);
  data.connection = addControl(data, window, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE,
                               120, 286, 476, 22);

  addLabel(data, window, L"Backend", 24, 314, 90);
  data.encoderValue = addControl(data, window, L"STATIC", L"--", SS_LEFT | SS_CENTERIMAGE,
                                 120, 314, 476, 22);

  addLabel(data, window, L"Live FPS", 24, 342, 90);
  data.fpsValue = addControl(data, window, L"STATIC", L"-- fps", SS_LEFT | SS_CENTERIMAGE,
                             120, 342, 130, 22);
  addLabel(data, window, L"Bitrate", 280, 342, 80);
  data.bitrateValue = addControl(data, window, L"STATIC", L"-- Mbps", SS_LEFT | SS_CENTERIMAGE,
                                 370, 342, 160, 22);

  addLabel(data, window, L"RTT", 24, 368, 90);
  data.rttValue = addControl(data, window, L"STATIC", L"-- ms", SS_LEFT | SS_CENTERIMAGE,
                             120, 368, 130, 22);
  addLabel(data, window, L"Dropped", 280, 368, 80);
  data.droppedValue = addControl(data, window, L"STATIC", L"0", SS_LEFT | SS_CENTERIMAGE,
                                 370, 368, 160, 22);

  addLabel(data, window, L"Activity Log", 24, 398, 120);
  data.status = addControl(data, window, L"EDIT", L"Ready.",
                           WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                           24, 424, 572, 140);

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
}

void rebuildForDpi(HWND window, WindowData& data, UINT newDpi) {
  StreamConfig snapshot = data.config;
  std::wstring ignoreError;
  readControls(data, snapshot, ignoreError);
  for (HWND ctrl : data.allControls) {
    if (ctrl) DestroyWindow(ctrl);
  }
  data.allControls.clear();
  data.dpi = newDpi;
  data.config = snapshot;
  createControls(window, data);
  renderActivityLog(data);
  updateControls(data);
  EnableWindow(data.adbCheck, data.adbRunning ? FALSE : TRUE);
  EnableWindow(data.viewer, data.viewerRunning ? FALSE : TRUE);
}

void handleCommand(HWND window, WindowData& data, int id) {
  if (id == kRefreshDisplaysId) {
    populateDisplays(data, true);
    setStatus(data, L"Refreshed display list.");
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
      createControls(window, *data);
      addTrayIcon(window, *data);
      SetTimer(window, kTimerId, kTimerPeriodMs, nullptr);
      updateControls(*data);
      return 0;
    }
    case WM_SIZE:
      if (wParam == SIZE_MINIMIZED && data->trayAdded) {
        ShowWindow(window, SW_HIDE);
        return 0;
      }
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
          updateControls(*data);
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
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      KillTimer(window, kTimerId);
      removeTrayIcon(window, *data);
      if (data->font) {
        DeleteObject(data->font);
        data->font = nullptr;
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
        std::atomic<bool>& processRunning) {
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW windowClass{};
  windowClass.cbSize = sizeof(windowClass);
  windowClass.hInstance = instance;
  windowClass.lpfnWndProc = windowProc;
  windowClass.lpszClassName = kWindowClass;
  windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
  windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    processRunning.store(false, std::memory_order_release);
    return 1;
  }

  WindowData data;
  data.configPath = configPath;
  data.config = std::move(config);
  data.activeConfig = data.config;
  data.state = &state;
  data.processRunning = &processRunning;

  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  const UINT systemDpi = GetDpiForSystem();
  RECT rect{0, 0, scale(kBaseClientWidth, systemDpi), scale(kBaseClientHeight, systemDpi)};
  AdjustWindowRectExForDpi(&rect, style, FALSE, 0, systemDpi);

  HWND window = CreateWindowExW(
      0, kWindowClass, L"USB Display Stream Control", style, CW_USEDEFAULT, CW_USEDEFAULT,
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

  ShowWindow(window, SW_SHOWNORMAL);
  UpdateWindow(window);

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
