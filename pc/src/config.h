#pragma once
#include <string>

struct Config {
  int width = 1920, height = 1200, fps = 60, bitrateKbps = 20000;
  bool hevc = false;
  std::string monitorMatch = "Virtual";
  bool applyMode = true;
  int port = 27183;
  bool inputEnabled = true;
};

// Loads a validated INI file. Missing keys keep defaults; errors identify the offending key.
bool loadConfig(const std::string& path, Config& cfg, std::string& error);
