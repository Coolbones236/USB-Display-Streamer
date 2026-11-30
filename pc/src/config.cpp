#include "config.h"
#include <algorithm>
#include <cctype>
#include <fstream>

static std::string trim(std::string s) {
  auto ws = [](unsigned char c) { return std::isspace(c); };
  s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), ws));
  s.erase(std::find_if_not(s.rbegin(), s.rend(), ws).base(), s.end());
  return s;
}

bool loadConfig(const std::string& path, Config& c) {
  std::ifstream f(path);
  if (!f) return false;
  std::string line;
  while (std::getline(f, line)) {
    if (auto p = line.find(';'); p != std::string::npos) line.erase(p);
    if (auto p = line.find('#'); p == 0) continue;
    auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
    try {
      if (k == "width") c.width = std::stoi(v);
      else if (k == "height") c.height = std::stoi(v);
      else if (k == "fps") c.fps = std::stoi(v);
      else if (k == "bitrate_kbps") c.bitrateKbps = std::stoi(v);
      else if (k == "codec") c.hevc = (v == "hevc" || v == "h265");
      else if (k == "monitor_match") c.monitorMatch = v;
      else if (k == "apply_mode") c.applyMode = (v == "true" || v == "1");
      else if (k == "port") c.port = std::stoi(v);
      else if (k == "enabled") c.inputEnabled = (v == "true" || v == "1");
    } catch (...) {}
  }
  return true;
}
