#pragma once
#include <string>

struct Config {
  int width = 1920, height = 1200, fps = 60, bitrateKbps = 20000;
  bool hevc = false;
  std::string encoder = "auto";  // auto, nvenc, amf, qsv, mf, software
  std::string monitorMatch = "Virtual Display Driver";
  bool applyMode = true;
  bool matchTabletMode = false;
  bool moveWindowsOnStop = true;
  int displayHz = 60;
  int port = 27183;
  std::string bindAddress = "127.0.0.1";
  bool tokenRequired = true;
  bool autoLaunchViewer = true;
  bool inputEnabled = true;
  bool audioEnabled = true;
};

// Loads a validated INI file. Missing keys keep defaults; errors identify the offending key.
bool loadConfig(const std::string& path, Config& cfg, std::string& error);
