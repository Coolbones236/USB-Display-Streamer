#include "stream_control.h"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

namespace {

std::string trim(std::string value) {
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const auto last = value.find_last_not_of(" \t\r\n");
  return value.substr(first, last - first + 1);
}

bool parseInteger(const std::string& value, int& result) {
  const char* begin = value.data();
  const char* end = begin + value.size();
  const auto parsed = std::from_chars(begin, end, result);
  return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool parseBool(const std::string& value, bool& result) {
  if (value == "true" || value == "1") { result = true; return true; }
  if (value == "false" || value == "0") { result = false; return true; }
  return false;
}

bool validate(const StreamConfig& config, std::string& error) {
  if (config.displayName.empty()) {
    error = "display_name must not be empty";
    return false;
  }
  if (config.displayName.find_first_of("\r\n;#") != std::string::npos) {
    error = "display_name must not contain line breaks or INI comment characters";
    return false;
  }
  if (config.width < 64 || config.width > 8192 || (config.width & 1) != 0) {
    error = "width must be an even integer in range 64..8192";
    return false;
  }
  if (config.height < 64 || config.height > 8192 || (config.height & 1) != 0) {
    error = "height must be an even integer in range 64..8192";
    return false;
  }
  if (config.port < 1 || config.port > 65535) {
    error = "port must be in range 1..65535";
    return false;
  }
  if (config.bindAddress.empty() ||
      config.bindAddress.find_first_of(" \t\r\n;#") != std::string::npos) {
    error = "bind_address must be a valid IPv4 address";
    return false;
  }
  if (config.bitrateKbps < 100 || config.bitrateKbps > 200000) {
    error = "bitrate_kbps must be in range 100..200000";
    return false;
  }
  if (config.fps < 1 || config.fps > 240) {
    error = "fps must be in range 1..240";
    return false;
  }
  if (config.codec != "h264" && config.codec != "hevc") {
    error = "codec must be h264 or hevc";
    return false;
  }
  if (config.encoder != "auto" && config.encoder != "nvenc" && config.encoder != "amf" &&
      config.encoder != "qsv" && config.encoder != "mf" && config.encoder != "software") {
    error = "encoder must be auto, nvenc, amf, qsv, mf, or software";
    return false;
  }
  error.clear();
  return true;
}

}  // namespace

bool readStreamConfig(const std::string& path, StreamConfig& config, std::string& error) {
  std::ifstream file(path);
  if (!file) {
    error = "cannot open config file '" + path + "'";
    return false;
  }

  StreamConfig parsed = config;
  std::string section;
  std::string line;
  std::size_t lineNumber = 0;
  auto fail = [&](const std::string& key, const std::string& reason) {
    std::ostringstream message;
    message << "line " << lineNumber << " key '" << key << "': " << reason;
    error = message.str();
    return false;
  };

  while (std::getline(file, line)) {
    ++lineNumber;
    line = trim(line);
    const auto comment = line.find_first_of(";#");
    if (comment != std::string::npos) line = trim(line.substr(0, comment));
    if (line.empty()) continue;

    if (line.front() == '[') {
      if (line.back() != ']') return fail(line, "malformed section header");
      section = trim(line.substr(1, line.size() - 2));
      continue;
    }

    const auto equals = line.find('=');
    if (equals == std::string::npos) return fail(line, "expected key=value");
    const std::string key = trim(line.substr(0, equals));
    const std::string value = trim(line.substr(equals + 1));
    const bool displayKey =
        (key == "display_name" || key == "monitor_match" || key == "match_tablet_mode" ||
         key == "move_windows_on_stop") &&
        (section.empty() || section == "display" || section == "stream");
    const bool netKey = (key == "port" || key == "bind_address") &&
        (section.empty() || section == "net");
    const bool videoKey =
        (key == "width" || key == "height" || key == "bitrate_kbps" || key == "fps" ||
         key == "codec" || key == "encoder") &&
        (section.empty() || section == "video");
    const bool audioKey = key == "enabled" && section == "audio";
    if (!displayKey && !netKey && !videoKey && !audioKey) continue;
    if (key.empty() || value.empty()) return fail(key, "empty key or value");

    int number = 0;
    bool flag = false;
    if (displayKey) {
      if (key == "match_tablet_mode") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.matchTabletMode = flag;
      } else if (key == "move_windows_on_stop") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.moveWindowsOnStop = flag;
      } else {
        parsed.displayName = value;
      }
    } else if (netKey) {
      if (key == "port") {
        if (!parseInteger(value, number)) return fail(key, "expected an integer");
        parsed.port = number;
      } else {
        parsed.bindAddress = value;
      }
    } else if (audioKey) {
      if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
      parsed.audioEnabled = flag;
    } else if (key == "width") {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.width = number;
    } else if (key == "height") {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.height = number;
    } else if (key == "bitrate_kbps") {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.bitrateKbps = number;
    } else if (key == "fps") {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.fps = number;
    } else if (key == "encoder") {
      parsed.encoder = (value == "x264") ? "software" : value;
    } else {
      if (value == "h264") parsed.codec = "h264";
      else if (value == "hevc" || value == "h265") parsed.codec = "hevc";
      else return fail(key, "must be h264 or hevc");
    }
  }

  if (!file.eof()) {
    error = "error reading config file '" + path + "'";
    return false;
  }
  if (!validate(parsed, error)) return false;

  config = std::move(parsed);
  error.clear();
  return true;
}

bool writeStreamConfig(const std::string& path, const StreamConfig& config, std::string& error) {
  if (!validate(config, error)) return false;

  std::vector<std::string> lines;
  std::ifstream existing(path);
  if (existing) {
    std::string line;
    while (std::getline(existing, line)) lines.push_back(std::move(line));
    if (!existing.eof()) {
      error = "error reading config file '" + path + "'";
      return false;
    }
  } else {
    std::error_code filesystemError;
    if (std::filesystem::exists(path, filesystemError) || filesystemError) {
      error = "cannot read config file '" + path + "'";
      return false;
    }
  }

  bool hasDisplay = false, hasMatchTablet = false, hasMoveWindows = false, hasPort = false,
       hasBind = false, hasWidth = false, hasHeight = false, hasBitrate = false, hasFps = false,
       hasCodec = false, hasEncoder = false, hasAudio = false;
  const std::string widthValue = std::to_string(config.width);
  const std::string heightValue = std::to_string(config.height);
  const std::string portValue = std::to_string(config.port);
  const std::string bitrateValue = std::to_string(config.bitrateKbps);
  const std::string fpsValue = std::to_string(config.fps);
  const std::string audioValue = config.audioEnabled ? "true" : "false";
  const std::string matchTabletValue = config.matchTabletMode ? "true" : "false";
  const std::string moveWindowsValue = config.moveWindowsOnStop ? "true" : "false";
  std::string section;
  for (auto& line : lines) {
    const std::string content = trim(line);
    if (!content.empty() && content.front() == '[' && content.back() == ']') {
      section = trim(content.substr(1, content.size() - 2));
      continue;
    }
    if (content.empty() || content.front() == ';' || content.front() == '#') continue;
    const auto equals = line.find('=');
    if (equals == std::string::npos) continue;
    const std::string key = trim(line.substr(0, equals));
    const std::string* value = nullptr;
    bool* found = nullptr;
    if (section == "display" && (key == "display_name" || key == "monitor_match")) {
      value = &config.displayName;
      found = &hasDisplay;
    } else if (section == "display" && key == "match_tablet_mode") {
      value = &matchTabletValue;
      found = &hasMatchTablet;
    } else if (section == "display" && key == "move_windows_on_stop") {
      value = &moveWindowsValue;
      found = &hasMoveWindows;
    } else if (section == "net" && key == "port") {
      value = &portValue;
      found = &hasPort;
    } else if (section == "net" && key == "bind_address") {
      value = &config.bindAddress;
      found = &hasBind;
    } else if (section == "video" && key == "width") {
      value = &widthValue;
      found = &hasWidth;
    } else if (section == "video" && key == "height") {
      value = &heightValue;
      found = &hasHeight;
    } else if (section == "video" && key == "bitrate_kbps") {
      value = &bitrateValue;
      found = &hasBitrate;
    } else if (section == "video" && key == "fps") {
      value = &fpsValue;
      found = &hasFps;
    } else if (section == "video" && key == "codec") {
      value = &config.codec;
      found = &hasCodec;
    } else if (section == "video" && key == "encoder") {
      value = &config.encoder;
      found = &hasEncoder;
    } else if (section == "audio" && key == "enabled") {
      value = &audioValue;
      found = &hasAudio;
    }
    if (!value) continue;

    const auto comment = line.find_first_of(";#", equals + 1);
    std::string updated = line.substr(0, equals + 1) + " " + *value;
    if (comment != std::string::npos) updated += "  " + line.substr(comment);
    line = std::move(updated);
    *found = true;
  }

  auto appendSection = [&](const char* name) {
    if (!lines.empty() && !lines.back().empty()) lines.emplace_back();
    lines.emplace_back(std::string("[") + name + "]");
  };
  if (!hasDisplay || (!hasMatchTablet && config.matchTabletMode) ||
      (!hasMoveWindows && !config.moveWindowsOnStop)) {
    appendSection("display");
    if (!hasDisplay) lines.emplace_back("monitor_match = " + config.displayName);
    if (!hasMatchTablet && config.matchTabletMode)
      lines.emplace_back("match_tablet_mode = true");
    if (!hasMoveWindows && !config.moveWindowsOnStop)
      lines.emplace_back("move_windows_on_stop = false");
  }
  if (!hasPort || (!hasBind && config.bindAddress != "127.0.0.1")) {
    appendSection("net");
    if (!hasPort) lines.emplace_back("port = " + std::to_string(config.port));
    if (!hasBind && config.bindAddress != "127.0.0.1")
      lines.emplace_back("bind_address = " + config.bindAddress);
  }
  if (!hasWidth || !hasHeight || !hasBitrate || !hasFps || !hasCodec ||
      (!hasEncoder && config.encoder != "auto")) {
    appendSection("video");
    if (!hasWidth) lines.emplace_back("width = " + std::to_string(config.width));
    if (!hasHeight) lines.emplace_back("height = " + std::to_string(config.height));
    if (!hasBitrate) lines.emplace_back("bitrate_kbps = " + std::to_string(config.bitrateKbps));
    if (!hasFps) lines.emplace_back("fps = " + std::to_string(config.fps));
    if (!hasCodec) lines.emplace_back("codec = " + config.codec);
    if (!hasEncoder && config.encoder != "auto")
      lines.emplace_back("encoder = " + config.encoder);
  }
  if (!hasAudio && !config.audioEnabled) {
    appendSection("audio");
    lines.emplace_back("enabled = false");
  }

  std::ofstream file(path, std::ios::out | std::ios::trunc);
  if (!file) {
    error = "cannot write config file '" + path + "'";
    return false;
  }
  for (const auto& line : lines) file << line << '\n';
  file.flush();
  if (!file) {
    error = "error writing config file '" + path + "'";
    return false;
  }
  error.clear();
  return true;
}

void HostControlState::requestStart() noexcept {
  command_.store(StreamCommand::Start, std::memory_order_release);
}

void HostControlState::requestStop() noexcept {
  command_.store(StreamCommand::Stop, std::memory_order_release);
}

StreamCommand HostControlState::consumeCommand() noexcept {
  return command_.exchange(StreamCommand::None, std::memory_order_acq_rel);
}

void HostControlState::requestApply(const StreamConfig& config) {
  std::lock_guard<std::mutex> lock(applyMutex_);
  pendingConfig_ = config;
  hasPendingConfig_ = true;
}

bool HostControlState::consumeApply(StreamConfig& out) {
  std::lock_guard<std::mutex> lock(applyMutex_);
  if (!hasPendingConfig_) return false;
  out = pendingConfig_;
  hasPendingConfig_ = false;
  return true;
}

void HostControlState::setActivePort(int port) noexcept {
  activePort_.store(port, std::memory_order_release);
}

int HostControlState::activePort() const noexcept {
  return activePort_.load(std::memory_order_acquire);
}

void HostControlState::setActiveEncoder(const std::string& name) {
  std::lock_guard<std::mutex> lock(encoderMutex_);
  activeEncoder_ = name;
}

std::string HostControlState::activeEncoder() const {
  std::lock_guard<std::mutex> lock(encoderMutex_);
  return activeEncoder_;
}

void HostControlState::setHostNotice(const std::string& notice) {
  std::lock_guard<std::mutex> lock(noticeMutex_);
  hostNotice_ = notice;
}

std::string HostControlState::consumeHostNotice() {
  std::lock_guard<std::mutex> lock(noticeMutex_);
  std::string out = std::move(hostNotice_);
  hostNotice_.clear();
  return out;
}

void HostControlState::appendLog(const std::string& line) {
  if (line.empty()) return;
  std::lock_guard<std::mutex> lock(logMutex_);
  constexpr std::size_t kMaxPendingLogs = 200;
  if (pendingLogs_.size() >= kMaxPendingLogs) pendingLogs_.pop_front();
  pendingLogs_.push_back(line);
}

std::vector<std::string> HostControlState::drainLogs() {
  std::lock_guard<std::mutex> lock(logMutex_);
  std::vector<std::string> out(pendingLogs_.begin(), pendingLogs_.end());
  pendingLogs_.clear();
  return out;
}

void HostControlState::setConnected(bool connected) noexcept {
  connected_.store(connected, std::memory_order_release);
}

bool HostControlState::isConnected() const noexcept {
  return connected_.load(std::memory_order_acquire);
}

void HostControlState::setStreaming(bool streaming) noexcept {
  streaming_.store(streaming, std::memory_order_release);
}

bool HostControlState::isStreaming() const noexcept {
  return streaming_.load(std::memory_order_acquire);
}

void HostControlState::setMoveWindowsOnStop(bool enabled) noexcept {
  moveWindowsOnStop_.store(enabled, std::memory_order_release);
}

bool HostControlState::moveWindowsOnStop() const noexcept {
  return moveWindowsOnStop_.load(std::memory_order_acquire);
}

void HostControlState::updateTelemetry(double fps, double bitrateKbps, double rttMs,
                                       uint64_t framesDropped) {
  std::lock_guard<std::mutex> lock(telemetryMutex_);
  telemetry_ = {fps, bitrateKbps, rttMs, framesDropped};
}

StreamTelemetry HostControlState::telemetry() const {
  std::lock_guard<std::mutex> lock(telemetryMutex_);
  return telemetry_;
}

void HostControlState::requestIdr() noexcept {
  idrRequested_.store(true, std::memory_order_release);
}

bool HostControlState::consumeIdrRequest() noexcept {
  return idrRequested_.exchange(false, std::memory_order_acq_rel);
}
