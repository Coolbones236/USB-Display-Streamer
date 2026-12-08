#pragma once

#include <atomic>
#include <mutex>
#include <string>

struct StreamConfig {
  std::string displayName = R"(\\.\DISPLAY29)";
  int port = 27183;
  int bitrateKbps = 20000;
  int fps = 60;
  std::string codec = "h264";
};

// Reads the supported stream settings from config.ini. Unrecognized settings are ignored.
// On failure, config is left unchanged and error describes the problem.
bool readStreamConfig(const std::string& path, StreamConfig& config, std::string& error);

// Writes the supported stream settings to config.ini, replacing any existing file.
bool writeStreamConfig(const std::string& path, const StreamConfig& config, std::string& error);

enum class StreamCommand {
  None,
  Start,
  Stop,
};

struct StreamTelemetry {
  double fps = 0.0;
  double bitrateKbps = 0.0;
};

class HostControlState {
 public:
  void requestStart() noexcept;
  void requestStop() noexcept;
  StreamCommand consumeCommand() noexcept;

  void setConnected(bool connected) noexcept;
  bool isConnected() const noexcept;

  void setStreaming(bool streaming) noexcept;
  bool isStreaming() const noexcept;

  void updateTelemetry(double fps, double bitrateKbps);
  StreamTelemetry telemetry() const;

  void requestIdr() noexcept;
  bool consumeIdrRequest() noexcept;

 private:
  std::atomic<StreamCommand> command_{StreamCommand::None};
  std::atomic<bool> connected_{false};
  std::atomic<bool> streaming_{false};
  std::atomic<bool> idrRequested_{false};
  mutable std::mutex telemetryMutex_;
  StreamTelemetry telemetry_;
};
