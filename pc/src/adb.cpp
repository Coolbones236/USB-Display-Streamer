#include "adb.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <sstream>
#include <thread>
#include <vector>

namespace adb {

// Runs a command hidden, captures output, and bounds execution even when the child stalls.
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

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  bool timedOut = false, pipeOpen = true;
  DWORD exitCode = STILL_ACTIVE;
  for (;;) {
    if (pipeOpen) {
      DWORD available = 0;
      if (PeekNamedPipe(rd, nullptr, 0, nullptr, &available, nullptr)) {
        while (available) {
          char buf[1024];
          DWORD n = 0;
          if (!ReadFile(rd, buf, (DWORD)std::min<size_t>(sizeof buf, available), &n, nullptr) || !n) {
            pipeOpen = false;
            break;
          }
          out.append(buf, n);
          available -= n;
        }
      } else {
        pipeOpen = false;
      }
    }
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) break;
    if (std::chrono::steady_clock::now() >= deadline) {
      timedOut = true;
      TerminateProcess(pi.hProcess, ERROR_TIMEOUT);
      WaitForSingleObject(pi.hProcess, 1000);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  GetExitCodeProcess(pi.hProcess, &exitCode);
  if (pipeOpen) {
    DWORD available = 0;
    while (PeekNamedPipe(rd, nullptr, 0, nullptr, &available, nullptr) && available) {
      char buf[1024];
      DWORD n = 0;
      if (!ReadFile(rd, buf, (DWORD)std::min<size_t>(sizeof buf, available), &n, nullptr) || !n) break;
      out.append(buf, n);
    }
  }
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  CloseHandle(rd);
  return !timedOut && exitCode == 0;
}

static State parseState(const std::string& state) {
  if (state == "device") return State::Ready;
  if (state == "unauthorized") return State::Unauthorized;
  if (state == "offline") return State::Offline;
  return State::NoDevice;
}

static bool safeSerial(const std::string& serial) {
  return !serial.empty() && serial.find_first_not_of(
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-") == std::string::npos;
}

const char* describe(State s) {
  switch (s) {
    case State::NoAdb: return "adb not found on PATH";
    case State::NoDevice: return "no device (check cable / USB debugging)";
    case State::Unauthorized: return "tablet unauthorized (accept the prompt)";
    case State::Offline: return "device offline (replug cable)";
    case State::Ambiguous: return "multiple ADB devices (select one with --serial)";
    case State::Ready: return "device ready";
  }
  return "?";
}

State deviceState(const std::string& requestedSerial, std::string& activeSerial) {
  activeSerial.clear();
  std::string out;
  if (!run("adb devices", out)) return State::NoAdb;
  if (out.find("is not recognized") != std::string::npos) return State::NoAdb;
  std::istringstream is(out);
  std::string line;
  std::getline(is, line);  // "List of devices attached"
  std::vector<std::pair<std::string, std::string>> devices;
  while (std::getline(is, line)) {
    std::istringstream fields(line);
    std::string serial, state;
    if (fields >> serial >> state) devices.emplace_back(serial, state);
  }
  if (!requestedSerial.empty()) {
    if (!safeSerial(requestedSerial)) return State::NoDevice;
    for (const auto& device : devices) {
      if (device.first == requestedSerial) {
        activeSerial = device.first;
        return parseState(device.second);
      }
    }
    return State::NoDevice;
  }
  if (devices.empty()) return State::NoDevice;
  if (devices.size() != 1) return State::Ambiguous;
  activeSerial = devices[0].first;
  return parseState(devices[0].second);
}

bool ensureReverse(int port, const std::string& serial) {
  if (port < 1 || port > 65535 || !safeSerial(serial)) return false;
  std::string out, p = std::to_string(port);
  if (!run("adb -s \"" + serial + "\" reverse tcp:" + p + " tcp:" + p, out)) return false;
  return out.find("error") == std::string::npos;
}

}  // namespace adb
