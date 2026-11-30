#include "adb.h"
#include <windows.h>
#include <sstream>

namespace adb {

// Runs a command line hidden, captures stdout. Returns false if it could not be launched.
static bool run(const std::string& cmd, std::string& out) {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

  STARTUPINFOA si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  si.hStdOutput = wr;
  si.hStdError = wr;
  PROCESS_INFORMATION pi{};
  std::string mutableCmd = cmd;
  BOOL ok = CreateProcessA(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(wr);
  if (!ok) { CloseHandle(rd); return false; }

  char buf[1024];
  DWORD n;
  while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n);
  WaitForSingleObject(pi.hProcess, 5000);
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  CloseHandle(rd);
  return true;
}

const char* describe(State s) {
  switch (s) {
    case State::NoAdb: return "adb not found on PATH";
    case State::NoDevice: return "no device (check cable / USB debugging)";
    case State::Unauthorized: return "tablet unauthorized (accept the prompt)";
    case State::Offline: return "device offline (replug cable)";
    case State::Ready: return "device ready";
  }
  return "?";
}

State deviceState() {
  std::string out;
  if (!run("adb devices", out)) return State::NoAdb;
  if (out.find("is not recognized") != std::string::npos) return State::NoAdb;
  std::istringstream is(out);
  std::string line;
  std::getline(is, line);  // "List of devices attached"
  while (std::getline(is, line)) {
    if (line.find("\tdevice") != std::string::npos) return State::Ready;
    if (line.find("\tunauthorized") != std::string::npos) return State::Unauthorized;
    if (line.find("\toffline") != std::string::npos) return State::Offline;
  }
  return State::NoDevice;
}

bool ensureReverse(int port) {
  std::string out, p = std::to_string(port);
  if (!run("adb reverse tcp:" + p + " tcp:" + p, out)) return false;
  return out.find("error") == std::string::npos;
}

}  // namespace adb
