#include "config.h"
#include "stream_control.h"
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
    file << "[video]\nwidth=1280\nheight=720\nfps=60\nbitrate_kbps=12000\ncodec=h264\nencoder=amf\n"
            "[display]\nmonitor_match=Virtual\napply_mode=false\nmatch_tablet_mode=true\n"
            "move_windows_on_stop=false\ndisplay_hz=120\n"
            "[net]\nport=30000\nbind_address=0.0.0.0\ntoken_required=false\nauto_launch_viewer=false\n"
            "[input]\nenabled=true\n[audio]\nenabled=false\n";
  }
  if (!loadConfig(path.string(), config, error) || config.width != 1280 ||
      config.height != 720 || config.port != 30000 || config.applyMode ||
      config.displayHz != 120 || !config.matchTabletMode || config.moveWindowsOnStop ||
      config.tokenRequired || config.autoLaunchViewer || config.encoder != "amf" ||
      config.bindAddress != "0.0.0.0" || config.audioEnabled) {
    std::filesystem::remove(path);
    return 1;
  }

  // Test StreamConfig round-trip preserving comments and unrelated keys.
  StreamConfig sc;
  if (!readStreamConfig(path.string(), sc, error) || sc.width != 1280 || sc.height != 720 ||
      sc.port != 30000 || sc.fps != 60 || sc.bitrateKbps != 12000 || sc.codec != "h264" ||
      sc.encoder != "amf" || sc.bindAddress != "0.0.0.0" || sc.audioEnabled ||
      !sc.matchTabletMode || sc.moveWindowsOnStop) {
    std::filesystem::remove(path);
    return 2;
  }
  sc.width = 1920;
  sc.height = 1200;
  sc.bitrateKbps = 25000;
  sc.codec = "hevc";
  sc.encoder = "software";
  sc.audioEnabled = true;
  sc.moveWindowsOnStop = true;
  if (!writeStreamConfig(path.string(), sc, error)) {
    std::filesystem::remove(path);
    return 3;
  }
  Config reloaded;
  if (!loadConfig(path.string(), reloaded, error) || reloaded.width != 1920 ||
      reloaded.height != 1200 || reloaded.bitrateKbps != 25000 || !reloaded.hevc ||
      reloaded.encoder != "software" || !reloaded.audioEnabled || !reloaded.moveWindowsOnStop ||
      reloaded.displayHz != 120 || reloaded.tokenRequired ||
      reloaded.bindAddress != "0.0.0.0") {
    std::filesystem::remove(path);
    return 4;
  }

  {
    std::ofstream file(path);
    file << "[video]\nfps=0\n";
  }
  const int oldFps = config.fps;
  if (loadConfig(path.string(), config, error) || error.find("fps") == std::string::npos ||
      config.fps != oldFps) {
    std::filesystem::remove(path);
    return 5;
  }

  {
    std::ofstream file(path);
    file << "[display]\ndisplay_hz=10\n";
  }
  if (loadConfig(path.string(), config, error) || error.find("display_hz") == std::string::npos) {
    std::filesystem::remove(path);
    return 6;
  }

  {
    std::ofstream file(path);
    file << "[net]\nport=65536\n";
  }
  if (loadConfig(path.string(), config, error) || error.find("port") == std::string::npos) {
    std::filesystem::remove(path);
    return 7;
  }

  std::filesystem::remove(path);
  return 0;
}
