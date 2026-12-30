#include "config.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <utility>

static std::string trim(std::string s) {
  auto ws = [](unsigned char c) { return std::isspace(c); };
  s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), ws));
  s.erase(std::find_if_not(s.rbegin(), s.rend(), ws).base(), s.end());
  return s;
}

static bool parseInt(const std::string& value, int& result) {
  try {
    size_t consumed = 0;
    result = std::stoi(value, &consumed);
    return consumed == value.size();
  } catch (...) {
    return false;
  }
}

static bool parseBool(const std::string& value, bool& result) {
  if (value == "true" || value == "1") { result = true; return true; }
  if (value == "false" || value == "0") { result = false; return true; }
  return false;
}

bool loadConfig(const std::string& path, Config& cfg, std::string& error) {
  std::ifstream file(path);
  if (!file) {
    error = "cannot open config file '" + path + "'";
    return false;
  }

  Config parsed = cfg;
  std::string section, line;
  size_t lineNumber = 0;
  auto fail = [&](const std::string& key, const std::string& reason) {
    std::ostringstream message;
    message << "line " << lineNumber << " key '" << key << "': " << reason;
    error = message.str();
    return false;
  };
  while (std::getline(file, line)) {
    ++lineNumber;
    line = trim(line);
    if (auto comment = line.find_first_of(";#"); comment != std::string::npos) line.erase(comment);
    line = trim(line);
    if (line.empty()) continue;
    if (line.front() == '[') {
      if (line.back() != ']') return fail(line, "malformed section header");
      section = trim(line.substr(1, line.size() - 2));
      if (section != "video" && section != "display" && section != "net" &&
          section != "input" && section != "audio")
        return fail("[" + section + "]", "unknown section");
      continue;
    }

    const auto eq = line.find('=');
    if (eq == std::string::npos) return fail(line, "expected key=value");
    const std::string key = trim(line.substr(0, eq));
    const std::string value = trim(line.substr(eq + 1));
    if (key.empty() || value.empty()) return fail(key.empty() ? line : key, "empty key or value");

    int number = 0;
    bool flag = false;
    if (section == "video") {
      if (key == "width" || key == "height" || key == "fps" || key == "bitrate_kbps") {
        if (!parseInt(value, number)) return fail(key, "expected an integer");
        if (key == "width" || key == "height") {
          if (number < 64 || number > 8192) return fail(key, "must be in range 64..8192");
          (key == "width" ? parsed.width : parsed.height) = number;
        } else if (key == "fps") {
          if (number < 1 || number > 240) return fail(key, "must be in range 1..240");
          parsed.fps = number;
        } else {
          if (number < 100 || number > 200000) return fail(key, "must be in range 100..200000");
          parsed.bitrateKbps = number;
        }
      } else if (key == "codec") {
        if (value == "h264") parsed.hevc = false;
        else if (value == "hevc" || value == "h265") parsed.hevc = true;
        else return fail(key, "must be h264 or hevc");
      } else if (key == "encoder") {
        if (value == "auto" || value == "nvenc" || value == "amf" || value == "qsv" ||
            value == "mf" || value == "software" || value == "x264") {
          parsed.encoder = (value == "x264") ? "software" : value;
        } else {
          return fail(key, "must be auto, nvenc, amf, qsv, mf, or software");
        }
      } else return fail(key, "unknown key in [video]");
    } else if (section == "display") {
      if (key == "monitor_match" || key == "display_name") parsed.monitorMatch = value;
      else if (key == "apply_mode") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.applyMode = flag;
      } else if (key == "match_tablet_mode") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.matchTabletMode = flag;
      } else if (key == "move_windows_on_stop") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.moveWindowsOnStop = flag;
      } else if (key == "display_hz") {
        if (!parseInt(value, number)) return fail(key, "expected an integer");
        if (number < 24 || number > 360) return fail(key, "must be in range 24..360");
        parsed.displayHz = number;
      } else return fail(key, "unknown key in [display]");
    } else if (section == "net") {
      if (key == "port") {
        if (!parseInt(value, number)) return fail(key, "expected an integer");
        if (number < 1 || number > 65535) return fail(key, "must be in range 1..65535");
        parsed.port = number;
      } else if (key == "bind_address") {
        if (value.empty() || value.find_first_of(" \t\r\n") != std::string::npos)
          return fail(key, "expected an IPv4 address (e.g. 127.0.0.1 or 0.0.0.0)");
        parsed.bindAddress = value;
      } else if (key == "token_required") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.tokenRequired = flag;
      } else if (key == "auto_launch_viewer") {
        if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
        parsed.autoLaunchViewer = flag;
      } else return fail(key, "unknown key in [net]");
    } else if (section == "input") {
      if (key != "enabled") return fail(key, "unknown key in [input]");
      if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
      parsed.inputEnabled = flag;
    } else if (section == "audio") {
      if (key != "enabled") return fail(key, "unknown key in [audio]");
      if (!parseBool(value, flag)) return fail(key, "must be true, false, 1, or 0");
      parsed.audioEnabled = flag;
    } else {
      return fail(key, "key must be inside a supported section");
    }
  }
  if (!file.eof()) {
    error = "error reading config file '" + path + "'";
    return false;
  }
  if (parsed.monitorMatch.empty()) {
    lineNumber = 0;
    return fail("monitor_match", "must not be empty");
  }
  cfg = std::move(parsed);
  error.clear();
  return true;
}
