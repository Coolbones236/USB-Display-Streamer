#include "config.h"
#include <chrono>
#include <filesystem>
#include <fstream>

int main() {
  const auto path = std::filesystem::temp_directory_path() /
      ("usb-display-config-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()) + ".ini");
  Config config;
  std::string error;
  {
    std::ofstream file(path);
    file << "[video]\nwidth=1280\nheight=720\nfps=60\nbitrate_kbps=12000\ncodec=h264\n"
            "[display]\nmonitor_match=Virtual\napply_mode=false\n"
            "[net]\nport=30000\n[input]\nenabled=true\n";
  }
  if (!loadConfig(path.string(), config, error) || config.width != 1280 ||
      config.height != 720 || config.port != 30000 || config.applyMode) {
    std::filesystem::remove(path);
    return 1;
  }

  {
    std::ofstream file(path);
    file << "[video]\nfps=0\n";
  }
  const int oldFps = config.fps;
  if (loadConfig(path.string(), config, error) || error.find("fps") == std::string::npos ||
      config.fps != oldFps) {
    std::filesystem::remove(path);
    return 2;
  }

  {
    std::ofstream file(path);
    file << "[net]\nport=65536\n";
  }
  if (loadConfig(path.string(), config, error) || error.find("port") == std::string::npos) {
    std::filesystem::remove(path);
    return 3;
  }
  std::filesystem::remove(path);
  return 0;
}
