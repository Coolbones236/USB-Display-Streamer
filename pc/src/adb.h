#pragma once
#include <string>

namespace adb {
enum class State { NoAdb, NoDevice, Unauthorized, Offline, Ambiguous, Ready };
const char* describe(State s);

// Queries `adb devices`; an empty requested serial is accepted only with one device.
State deviceState(const std::string& requestedSerial, std::string& activeSerial);

// Runs `adb -s <serial> reverse tcp:<port> tcp:<port>`.
bool ensureReverse(int port, const std::string& serial);
}  // namespace adb
