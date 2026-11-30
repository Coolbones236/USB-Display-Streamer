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

// Loads a simple INI file; missing keys keep defaults. Returns false if the file can't be opened.
bool loadConfig(const std::string& path, Config& cfg);
