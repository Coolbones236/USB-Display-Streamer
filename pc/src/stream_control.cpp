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

bool validate(const StreamConfig& config, std::string& error) {
  if (config.displayName.empty()) {
    error = "display_name must not be empty";
    return false;
  }
  if (config.displayName.find_first_of("\r\n;#") != std::string::npos) {
    error = "display_name must not contain line breaks or INI comment characters";
    return false;
  }
  if (config.port < 1 || config.port > 65535) {
    error = "port must be in range 1..65535";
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
    const bool displayKey = (key == "display_name" || key == "monitor_match") &&
        (section.empty() || section == "display" || section == "stream");
    const bool portKey = key == "port" && (section.empty() || section == "net");
    const bool videoKey = (key == "bitrate_kbps" || key == "fps" || key == "codec") &&
        (section.empty() || section == "video");
    if (!displayKey && !portKey && !videoKey) continue;
    if (key.empty() || value.empty()) return fail(key, "empty key or value");

    int number = 0;
    if (displayKey) {
      parsed.displayName = value;
    } else if (portKey) {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.port = number;
    } else if (key == "bitrate_kbps") {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.bitrateKbps = number;
    } else if (key == "fps") {
      if (!parseInteger(value, number)) return fail(key, "expected an integer");
      parsed.fps = number;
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

  bool hasDisplay = false, hasPort = false, hasBitrate = false, hasFps = false, hasCodec = false;
  const std::string portValue = std::to_string(config.port);
  const std::string bitrateValue = std::to_string(config.bitrateKbps);
  const std::string fpsValue = std::to_string(config.fps);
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
    if (section == "display" &&
        (key == "display_name" || key == "monitor_match")) {
      value = &config.displayName;
      found = &hasDisplay;
    } else if (section == "net" && key == "port") {
      value = &portValue;
      found = &hasPort;
    } else if (section == "video" && key == "bitrate_kbps") {
      value = &bitrateValue;
      found = &hasBitrate;
    } else if (section == "video" && key == "fps") {
      value = &fpsValue;
      found = &hasFps;
    } else if (section == "video" && key == "codec") {
      value = &config.codec;
      found = &hasCodec;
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
  if (!hasDisplay) {
    appendSection("display");
    lines.emplace_back("display_name = " + config.displayName);
  }
  if (!hasPort) {
    appendSection("net");
    lines.emplace_back("port = " + std::to_string(config.port));
  }
  if (!hasBitrate || !hasFps || !hasCodec) {
    appendSection("video");
    if (!hasBitrate) lines.emplace_back("bitrate_kbps = " + std::to_string(config.bitrateKbps));
    if (!hasFps) lines.emplace_back("fps = " + std::to_string(config.fps));
    if (!hasCodec) lines.emplace_back("codec = " + config.codec);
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

void HostControlState::updateTelemetry(double fps, double bitrateKbps) {
  std::lock_guard<std::mutex> lock(telemetryMutex_);
  telemetry_ = {fps, bitrateKbps};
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
