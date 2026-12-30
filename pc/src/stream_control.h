#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

struct StreamConfig {
  std::string displayName = "Virtual Display Driver";
  int width = 1920;
  int height = 1200;
  int port = 27183;
  std::string bindAddress = "127.0.0.1";
  int bitrateKbps = 20000;
  int fps = 60;
  std::string codec = "h264";
  std::string encoder = "auto";
  bool audioEnabled = true;
  bool matchTabletMode = false;
  bool moveWindowsOnStop = true;
};

// Reads the supported stream settings from config.ini. Unrecognized settings are ignored.
// On failure, config is left unchanged and error describes the problem.
bool readStreamConfig(const std::string& path, StreamConfig& config, std::string& error);

// Writes the supported stream settings to config.ini, preserving comments and unrelated keys.
bool writeStreamConfig(const std::string& path, const StreamConfig& config, std::string& error);

enum class StreamCommand {
  None,
  Start,
  Stop,
};

struct StreamTelemetry {
  double fps = 0.0;
  double bitrateKbps = 0.0;
  double rttMs = 0.0;
  uint64_t framesDropped = 0;
};

class HostControlState {
 public:
  void requestStart() noexcept;
  void requestStop() noexcept;
  StreamCommand consumeCommand() noexcept;

  void requestApply(const StreamConfig& config);
  bool consumeApply(StreamConfig& out);

  void setActivePort(int port) noexcept;
  int activePort() const noexcept;

  void setActiveEncoder(const std::string& name);
  std::string activeEncoder() const;

  void setHostNotice(const std::string& notice);
  std::string consumeHostNotice();

  void appendLog(const std::string& line);
  std::vector<std::string> drainLogs();

  void setConnected(bool connected) noexcept;
  bool isConnected() const noexcept;

  void setStreaming(bool streaming) noexcept;
  bool isStreaming() const noexcept;

  void setMoveWindowsOnStop(bool enabled) noexcept;
  bool moveWindowsOnStop() const noexcept;

  void updateTelemetry(double fps, double bitrateKbps, double rttMs = 0.0,
                       uint64_t framesDropped = 0);
  StreamTelemetry telemetry() const;

  void requestIdr() noexcept;
  bool consumeIdrRequest() noexcept;

 private:
  std::atomic<StreamCommand> command_{StreamCommand::None};
  std::atomic<bool> connected_{false};
  std::atomic<bool> streaming_{false};
  std::atomic<bool> moveWindowsOnStop_{true};
  std::atomic<bool> idrRequested_{false};
  std::atomic<int> activePort_{27183};

  mutable std::mutex applyMutex_;
  bool hasPendingConfig_ = false;
  StreamConfig pendingConfig_;

  mutable std::mutex encoderMutex_;
  std::string activeEncoder_;

  mutable std::mutex noticeMutex_;
  std::string hostNotice_;

  mutable std::mutex logMutex_;
  std::deque<std::string> pendingLogs_;

  mutable std::mutex telemetryMutex_;
  StreamTelemetry telemetry_;
};
