#include "gui_win32.h"

#include <windows.h>

#include <cerrno>
#include <cstdlib>
#include <cwchar>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace gui_win32 {
namespace {

constexpr wchar_t kWindowClass[] = L"UsbDisplayControlWindow";
constexpr UINT kTimerId = 1;
constexpr UINT kTimerPeriodMs = 250;
constexpr UINT kSaveResult = WM_APP + 2;
constexpr UINT kScriptResult = WM_APP + 3;
constexpr int kDisplayId = 1001;
constexpr int kPortId = 1002;
constexpr int kBitrateId = 1003;
constexpr int kFpsId = 1004;
constexpr int kCodecId = 1005;
constexpr int kStartId = 1010;
constexpr int kStopId = 1011;
constexpr int kSaveId = 1012;
constexpr int kAdbId = 1013;
constexpr int kViewerId = 1014;
std::mutex configFileMutex;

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
  int activePort = 27183;
  HostControlState* state = nullptr;
  std::atomic<bool>* processRunning = nullptr;
  HWND display = nullptr;
  HWND port = nullptr;
  HWND bitrate = nullptr;
  HWND fps = nullptr;
  HWND codec = nullptr;
  HWND start = nullptr;
  HWND stop = nullptr;
  HWND adbCheck = nullptr;
  HWND viewer = nullptr;
  HWND status = nullptr;
  HWND connection = nullptr;
  HWND fpsValue = nullptr;
  HWND bitrateValue = nullptr;
  bool adbRunning = false;
  bool viewerRunning = false;
  std::shared_ptr<ScriptResultQueue> scriptResults =
      std::make_shared<ScriptResultQueue>();
};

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

HWND addControl(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style,
                int x, int y, int width, int height, int id = 0) {
  HWND control = CreateWindowExW(
      0, type, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height, parent,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  SendMessageW(control, WM_SETFONT,
              reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
  return control;
}

void addLabel(HWND parent, const wchar_t* text, int x, int y, int width = 140) {
  addControl(parent, L"STATIC", text, SS_LEFT, x, y, width, 22);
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
  const LRESULT selection = SendMessageW(data.codec, CB_GETCURSEL, 0, 0);
  if (selection == CB_ERR) {
    error = L"Select a codec.";
    return false;
  }
  config.codec = selection == 1 ? "hevc" : "h264";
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

void setStatus(WindowData& data, const std::wstring& text) {
  setText(data.status, text);
}

void updateControls(WindowData& data) {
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

  const StreamTelemetry telemetry = data.state->telemetry();
  wchar_t value[64]{};
  if (!streaming) {
    setText(data.fpsValue, L"-- fps");
    setText(data.bitrateValue, L"-- Mbps");
    return;
  }
  std::swprintf(value, std::size(value), L"%.1f fps", telemetry.fps);
  setText(data.fpsValue, value);
  std::swprintf(value, std::size(value), L"%.1f Mbps", telemetry.bitrateKbps / 1000.0);
  setText(data.bitrateValue, value);
}

void createControls(HWND window, WindowData& data) {
  addLabel(window, L"Display name", 28, 28);
  data.display = addControl(window, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL,
                            190, 25, 370, 25, kDisplayId);
  addLabel(window, L"Port", 28, 66);
  data.port = addControl(window, L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL,
                         190, 63, 130, 25, kPortId);
  addLabel(window, L"Bitrate (kbps)", 28, 104);
  data.bitrate = addControl(window, L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL,
                            190, 101, 130, 25, kBitrateId);
  addLabel(window, L"Frame rate (FPS)", 28, 142);
  data.fps = addControl(window, L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL,
                        190, 139, 130, 25, kFpsId);
  addLabel(window, L"Codec", 28, 180);
  data.codec = addControl(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                          190, 177, 130, 120, kCodecId);
  SendMessageW(data.codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"h264"));
  SendMessageW(data.codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"hevc"));

  data.start = addControl(window, L"BUTTON", L"Start Stream", BS_PUSHBUTTON,
                          28, 222, 125, 32, kStartId);
  data.stop = addControl(window, L"BUTTON", L"Stop Stream", BS_PUSHBUTTON,
                         163, 222, 125, 32, kStopId);
  addControl(window, L"BUTTON", L"Save Config", BS_PUSHBUTTON,
             298, 222, 125, 32, kSaveId);
  data.adbCheck = addControl(window, L"BUTTON", L"Run ADB Check", BS_PUSHBUTTON,
                             28, 266, 180, 32, kAdbId);
  data.viewer = addControl(window, L"BUTTON", L"Launch Android Viewer", BS_PUSHBUTTON,
                           218, 266, 205, 32, kViewerId);

  addLabel(window, L"Status", 28, 316, 95);
  data.connection = addControl(window, L"STATIC", L"", SS_LEFT,
                               125, 316, 435, 22);
  addLabel(window, L"Live FPS", 28, 346, 95);
  data.fpsValue = addControl(window, L"STATIC", L"-- fps", SS_LEFT,
                             125, 346, 160, 22);
  addLabel(window, L"Live bitrate", 300, 346, 100);
  data.bitrateValue = addControl(window, L"STATIC", L"-- Mbps", SS_LEFT,
                                 405, 346, 155, 22);
  data.status = addControl(window, L"STATIC", L"Ready.", SS_LEFT,
                           28, 382, 532, 22);

  setText(data.display, toWide(data.config.displayName));
  setText(data.port, std::to_wstring(data.config.port));
  setText(data.bitrate, std::to_wstring(data.config.bitrateKbps));
  setText(data.fps, std::to_wstring(data.config.fps));
  SendMessageW(data.codec, CB_SETCURSEL,
               data.config.codec == "hevc" ? 1 : 0, 0);
}

void handleCommand(HWND window, WindowData& data, int id) {
  if (id == kStartId) {
    StreamConfig current;
    std::wstring error;
    if (!readControls(data, current, error)) {
      setStatus(data, error);
      return;
    }
    data.config = std::move(current);
    data.state->requestStart();
    setStatus(data, L"Start requested. Edited settings take effect after restart.");
  } else if (id == kStopId) {
    data.state->requestStop();
    setStatus(data, L"Stop requested.");
  } else if (id == kSaveId) {
    StreamConfig current;
    std::wstring error;
    if (!readControls(data, current, error)) {
      setStatus(data, error);
      return;
    }
    data.config = current;
    setStatus(data, L"Saving config.ini...");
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
    const int port = data.activePort;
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
    case WM_CREATE:
      createControls(window, *data);
      SetTimer(window, kTimerId, kTimerPeriodMs, nullptr);
      updateControls(*data);
      return 0;
    case WM_COMMAND:
      if (HIWORD(wParam) == BN_CLICKED) {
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
      setStatus(*data, wParam ? L"Config saved. Restart usb-display.exe to apply settings."
                              : L"Could not save config.ini.");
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
      for (wchar_t& ch : output) {
        if (ch == L'\r' || ch == L'\n') ch = L' ';
      }
      if (!output.empty()) {
        constexpr std::size_t kMaxStatusOutput = 120;
        if (output.size() > kMaxStatusOutput) {
          output.resize(kMaxStatusOutput);
          output += L"...";
        }
        status += L": ";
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
      data->state->requestStop();
      data->processRunning->store(false, std::memory_order_release);
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

int run(const std::string& configPath, StreamConfig config, HostControlState& state,
        std::atomic<bool>& processRunning) {
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW windowClass{};
  windowClass.cbSize = sizeof(windowClass);
  windowClass.hInstance = instance;
  windowClass.lpfnWndProc = windowProc;
  windowClass.lpszClassName = kWindowClass;
  windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW; UNICODE is not defined
  windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    processRunning.store(false, std::memory_order_release);
    return 1;
  }

  WindowData data;
  data.configPath = configPath;
  data.config = std::move(config);
  data.activeConfig = data.config;
  data.activePort = data.activeConfig.port;
  data.state = &state;
  data.processRunning = &processRunning;
  HWND window = CreateWindowExW(
      0, kWindowClass, L"USB Display Stream Control",
      WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
      CW_USEDEFAULT, CW_USEDEFAULT, 600, 455, nullptr, nullptr, instance, &data);
  if (!window) {
    processRunning.store(false, std::memory_order_release);
    return 1;
  }
  ShowWindow(window, SW_SHOWNORMAL);
  UpdateWindow(window);

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

}  // namespace gui_win32
