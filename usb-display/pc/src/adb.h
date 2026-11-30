#pragma once
#include <string>

namespace adb {
enum class State { NoAdb, NoDevice, Unauthorized, Offline, Ready };
const char* describe(State s);

// Queries `adb devices` and reports the state of the first device.
State deviceState();

// Runs `adb reverse tcp:<port> tcp:<port>`. Safe to call repeatedly (e.g. after replug).
bool ensureReverse(int port);
}  // namespace adb
