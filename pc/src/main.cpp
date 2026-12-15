#include <windows.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>
#include "adb.h"
#include "capture.h"
#include "config.h"
#include "display_manager.h"
#include "encoder.h"
#include "gui_win32.h"
#include "input.h"
#include "server.h"
#include "stream_control.h"

using Clock = std::chrono::steady_clock;
static std::atomic<bool> g_run{true};

static uint64_t nowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}

static void printMonitors() {
  for (auto& m : display::list()) {
    std::wprintf(L"%s  \"%s\"  %s%s  rect=(%ld,%ld)-(%ld,%ld)\n", m.gdiName.c_str(),
                 m.deviceString.c_str(), m.attached ? L"attached" : L"detached",
                 m.primary ? L" primary" : L"", m.rect.left, m.rect.top, m.rect.right, m.rect.bottom);
  }
}

int main(int argc, char** argv) {
  std::string cfgPath = "config.ini";
  std::string requestedSerial;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--list")) { printMonitors(); return 0; }
    if (!std::strcmp(argv[i], "--config") && i + 1 < argc) cfgPath = argv[++i];
    if (!std::strcmp(argv[i], "--serial") && i + 1 < argc) requestedSerial = argv[++i];
  }
  Config cfg;
  std::string configError;
  if (!loadConfig(cfgPath, cfg, configError)) {
    if (configError.find("cannot open config file") != 0) {
      std::fprintf(stderr, "[cfg] %s\n", configError.c_str());
      return 1;
    }
    std::printf("[cfg] %s not found, using defaults\n", cfgPath.c_str());
  }
  // Seed with the values above so a key missing from config.ini keeps its default.
  StreamConfig streamConfig{cfg.monitorMatch, cfg.port, cfg.bitrateKbps, cfg.fps,
                            cfg.hevc ? "hevc" : "h264"};
  if (!readStreamConfig(cfgPath, streamConfig, configError) &&
      configError.find("cannot open config file") != 0) {
    std::fprintf(stderr, "[cfg] %s\n", configError.c_str());
    return 1;
  }
  cfg.monitorMatch = streamConfig.displayName;
  cfg.port = streamConfig.port;
  cfg.fps = streamConfig.fps;
  cfg.bitrateKbps = streamConfig.bitrateKbps;
  cfg.hevc = streamConfig.codec == "hevc";

  SetConsoleCtrlHandler([](DWORD) -> BOOL { g_run = false; return TRUE; }, TRUE);
  // Per-monitor DPI awareness so monitor rects and injected coordinates are real pixels.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  Stats stats;
  Server server(cfg.port, stats);
  Encoder encoder;
  std::atomic<int> streamWidth{cfg.width}, streamHeight{cfg.height};
  std::atomic<bool> streamReady{false};
  InputInjector input;
  if (cfg.inputEnabled && !input.init()) std::printf("[input] touch/pen injection unavailable\n");

  server.makeConfig = [&] {
    if (!streamReady.load()) return std::vector<uint8_t>{};
    std::vector<uint8_t> p(1 + 2 + 2 + 2 + 4 + 2);
    p[0] = cfg.hevc ? 1 : 0;
    uint16_t w = (uint16_t)streamWidth.load(), h = (uint16_t)streamHeight.load(), f = cfg.fps;
    uint32_t b = cfg.bitrateKbps;
    uint16_t port = cfg.port;
    std::memcpy(&p[1], &w, 2); std::memcpy(&p[3], &h, 2);
    std::memcpy(&p[5], &f, 2); std::memcpy(&p[7], &b, 4);
    std::memcpy(&p[11], &port, 2);
    return p;
  };
  server.onClientReady = [&] { encoder.requestKeyframe(); };
  server.onClientDisconnected = [&] { input.releaseAll(); };
  server.onIdrRequest = [&] { encoder.requestKeyframe(); };
  server.onTouch([&](const proto::TouchEvent* e, int n) { if (cfg.inputEnabled) input.handle(e, n); });
  server.onScroll([&](float x, float y, float cx, float cy) {
    if (cfg.inputEnabled) input.scroll(x, y, cx, cy);
  });
  server.onKey([&](uint8_t kind, uint16_t code, bool down) { if (cfg.inputEnabled) input.key(kind, code, down); });
  if (!server.start()) { std::fprintf(stderr, "Cannot listen on 127.0.0.1:%d\n", cfg.port); return 1; }

  HostControlState controlState;
  controlState.setStreaming(true);
  std::atomic<int> guiResult{0};
  std::thread guiThread;
  try {
    guiThread = std::thread([&] {
      guiResult = gui_win32::run(cfgPath, streamConfig, controlState, g_run);
    });
  } catch (const std::system_error& e) {
    std::fprintf(stderr, "Cannot start control window: %s\n", e.what());
    server.stop();
    return 1;
  }

  // `adb` can take seconds to answer, so it is supervised off the capture/encode thread.
  std::thread adbThread([&] {
    adb::State lastAdb = adb::State::NoAdb;
    std::string activeSerial;
    while (g_run) {
      const auto st = adb::deviceState(requestedSerial, activeSerial);
      if (st != lastAdb) std::printf("[adb] %s\n", adb::describe(st));
      // (Re)create the reverse tunnel whenever the device (re)appears or nothing is connected.
      if (st == adb::State::Ready && (lastAdb != adb::State::Ready || !stats.connected)) {
        if (!adb::ensureReverse(cfg.port, activeSerial)) std::printf("[adb] reverse failed\n");
      }
      lastAdb = st;
      for (int i = 0; i < 40 && g_run; ++i) Sleep(50);  // poll every ~2 s
    }
  });

  Capture cap;
  bool capReady = false, encReady = false;
  bool streamingActive = true;
  MonitorInfo mon;
  auto lastStatus = Clock::now();
  uint64_t lastSent = 0, lastBytes = 0;
  auto encodeFrame = [&](ID3D11Texture2D* tex, uint64_t timestamp) {
    bool ok = encoder.encode(tex, timestamp, [&](EncodedPacket&& p) {
      server.sendVideo(p.data.data(), p.data.size(), p.key, p.ptsUs);
    });
    stats.encodeMs = (nowUs() - timestamp) / 1000.0;
    if (!ok) {
      std::printf("[encoder] error, restarting encoder\n");
      encReady = false;
      streamReady = false;
    }
  };

  while (g_run) {
    auto now = Clock::now();
    switch (controlState.consumeCommand()) {
      case StreamCommand::Start:
        streamingActive = true;
        controlState.setStreaming(true);
        break;
      case StreamCommand::Stop:
        streamingActive = false;
        controlState.setStreaming(false);
        controlState.setConnected(false);
        break;
      case StreamCommand::None:
        break;
    }

    if (!streamingActive) {
      Sleep(50);
      continue;
    }

    // --- Make sure the virtual monitor, capture and encoder exist ---
    if (!capReady) {
      if (!display::find(cfg.monitorMatch, mon)) {
        std::printf("[display] no attached monitor matching \"%s\" (run --list)\n", cfg.monitorMatch.c_str());
        Sleep(1000);
        continue;
      }
      if (cfg.applyMode && !display::applyMode(mon, cfg.width, cfg.height, cfg.fps))
        std::printf("[display] could not set %dx%d@%d; using current mode\n", cfg.width, cfg.height, cfg.fps);
      display::find(cfg.monitorMatch, mon);  // refresh rect after a mode change
      input.setTarget(mon.rect);
      capReady = cap.init(mon.gdiName);
      encReady = false;
      if (!capReady) { std::printf("[capture] init failed, retrying\n"); Sleep(1000); continue; }
    }
    if (!encReady) {
      // Encode at the captured size so the tablet gets a 1:1 picture.
      // The tablet only learns the size from CONFIG, so make it reconnect if it changed.
      if (server.hasClient() && (streamWidth != cap.width() || streamHeight != cap.height()))
        server.dropClient();
      streamWidth = cap.width();
      streamHeight = cap.height();
      encReady = encoder.init(cap.device(), cap.context(), streamWidth.load(), streamHeight.load(), cfg.fps,
                              cfg.bitrateKbps, cfg.hevc);
      if (!encReady) { std::printf("[encoder] init failed, retrying\n"); Sleep(2000); continue; }
      streamReady = true;
    }

    if (!server.hasClient()) {  // nothing to stream to: don't burn GPU
      Sleep(50);
    } else {
      server.sendCursor(mon.rect.left, mon.rect.top, mon.rect.right - mon.rect.left,
                        mon.rect.bottom - mon.rect.top);
      ID3D11Texture2D* tex = nullptr;
      int r = cap.acquire(1000 / cfg.fps + 2, &tex);
      if (r < 0) {  // ACCESS_LOST: resolution change, secure desktop, GPU reset
        std::printf("[capture] lost, re-initializing\n");
        streamReady = false;
        capReady = false;
        Sleep(200);
        continue;
      }
      if (r == 1) {
        uint64_t t = nowUs();
        encodeFrame(tex, t);
        tex->Release();
        cap.releaseFrame();
      } else if (encoder.keyframePending() && cap.lastFrame()) {
        encodeFrame(cap.lastFrame(), nowUs());
      }
    }

    // --- Diagnostics line, once per second ---
    if (now - lastStatus >= std::chrono::seconds(1)) {
      auto secs = std::chrono::duration<double>(now - lastStatus).count();
      lastStatus = now;
      uint64_t sent = stats.framesSent, bytes = stats.bytesSent;
      const double fps = (sent - lastSent) / secs;
      const double bitrateKbps = (bytes - lastBytes) * 8 / secs / 1000.0;
      controlState.setConnected(stats.connected);
      controlState.updateTelemetry(fps, bitrateKbps);
      std::printf("[stat] %s | %dx%d | %.0f fps | %.1f Mbps | enc %.1f ms | rtt %.1f ms | dropped %llu\n",
                  stats.connected ? "CONNECTED" : "waiting", streamWidth.load(), streamHeight.load(),
                  fps, bitrateKbps / 1000.0, stats.encodeMs.load(),
                  stats.rttMs.load(), (unsigned long long)stats.framesDropped.load());
      lastSent = sent;
      lastBytes = bytes;
    }
  }
  controlState.setStreaming(false);
  controlState.setConnected(false);
  server.stop();
  if (adbThread.joinable()) adbThread.join();
  if (guiThread.joinable()) guiThread.join();
  return guiResult.load();
}
