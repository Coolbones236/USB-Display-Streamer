#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <thread>
#include "adb.h"
#include "audio.h"
#include "auth.h"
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
  StreamConfig streamConfig{cfg.monitorMatch, cfg.width, cfg.height, cfg.port, cfg.bindAddress,
                            cfg.bitrateKbps, cfg.fps, cfg.hevc ? "hevc" : "h264", cfg.encoder,
                            cfg.audioEnabled};
  if (!readStreamConfig(cfgPath, streamConfig, configError) &&
      configError.find("cannot open config file") != 0) {
    std::fprintf(stderr, "[cfg] %s\n", configError.c_str());
    return 1;
  }
  cfg.monitorMatch = streamConfig.displayName;
  cfg.width = streamConfig.width;
  cfg.height = streamConfig.height;
  cfg.port = streamConfig.port;
  cfg.bindAddress = streamConfig.bindAddress;
  cfg.fps = streamConfig.fps;
  cfg.bitrateKbps = streamConfig.bitrateKbps;
  cfg.hevc = streamConfig.codec == "hevc";
  cfg.encoder = streamConfig.encoder;
  cfg.audioEnabled = streamConfig.audioEnabled;

  SetConsoleCtrlHandler([](DWORD) -> BOOL { g_run = false; return TRUE; }, TRUE);
  // Per-monitor DPI awareness so monitor rects and injected coordinates are real pixels.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  Stats stats;
  Server server(cfg.port, stats);
  server.setBindAddress(cfg.bindAddress);

  // Always load/create pairing token so enabling LAN mode later works immediately.
  auth::Token token{};
  std::string tokenHex, tokenError;
  const std::string tokenPath = auth::defaultTokenPath();
  const bool forceAuthForLan = cfg.bindAddress != "127.0.0.1";
  const bool requireToken = cfg.tokenRequired || forceAuthForLan;
  if (requireToken) {
    if (!auth::loadOrCreateToken(tokenPath, token, tokenHex, tokenError)) {
      std::fprintf(stderr, "[auth] %s\n", tokenError.c_str());
      return 1;
    }
    server.setAuthToken(token, true);
    if (forceAuthForLan && !cfg.tokenRequired) {
      std::printf("[auth] forcing pairing token because bind_address is %s\n",
                  cfg.bindAddress.c_str());
    }
    std::printf("[auth] pairing token loaded (%s)\n", tokenPath.c_str());
  } else {
    auth::loadOrCreateToken(tokenPath, token, tokenHex, tokenError);
    server.setAuthToken({}, false);
    std::printf("[auth] WARNING: pairing token disabled (token_required = false)\n");
  }

  Encoder encoder;
  std::atomic<int> streamWidth{cfg.width}, streamHeight{cfg.height};
  std::atomic<int> streamFps{cfg.fps}, streamBitrate{cfg.bitrateKbps}, activePort{cfg.port};
  std::atomic<bool> streamHevc{cfg.hevc};
  std::atomic<bool> streamReady{false};
  std::atomic<bool> streamingActiveFlag{true};
  std::atomic<bool> audioEnabledFlag{cfg.audioEnabled};
  InputInjector input;
  if (cfg.inputEnabled && !input.init()) std::printf("[input] touch/pen injection unavailable\n");

  server.makeConfig = [&] {
    if (!streamReady.load()) return std::vector<uint8_t>{};
    std::vector<uint8_t> p(1 + 2 + 2 + 2 + 4 + 2);
    p[0] = streamHevc.load() ? 1 : 0;
    uint16_t w = (uint16_t)streamWidth.load(), h = (uint16_t)streamHeight.load();
    uint16_t f = (uint16_t)streamFps.load();
    uint32_t b = (uint32_t)streamBitrate.load();
    uint16_t port = (uint16_t)activePort.load();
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
  if (!server.start()) {
    std::fprintf(stderr, "Cannot listen on %s:%d\n", cfg.bindAddress.c_str(), cfg.port);
    return 1;
  }
  std::printf("[net] listening on %s:%d\n", cfg.bindAddress.c_str(), cfg.port);

  AudioCapture audio;
  audio.start(
      [&] {
        return g_run.load() && streamingActiveFlag.load() && audioEnabledFlag.load() &&
               server.hasClient();
      },
      [&](uint32_t sampleRate, uint8_t channels, const int16_t* samples, size_t sampleCount) {
        server.sendAudio(sampleRate, channels, samples, sampleCount, nowUs());
      });

  HostControlState controlState;
  controlState.setStreaming(true);
  controlState.setActivePort(cfg.port);
  std::atomic<int> guiResult{0};
  std::thread guiThread;
  try {
    guiThread = std::thread([&] {
      guiResult = gui_win32::run(cfgPath, streamConfig, controlState, g_run);
    });
  } catch (const std::system_error& e) {
    std::fprintf(stderr, "Cannot start control window: %s\n", e.what());
    audio.stop();
    server.stop();
    return 1;
  }

  // `adb` can take seconds to answer, so it is supervised off the capture/encode thread.
  std::thread adbThread([&] {
    adb::State lastAdb = adb::State::NoAdb;
    int lastPort = -1;
    std::string activeSerial;
    while (g_run) {
      const auto st = adb::deviceState(requestedSerial, activeSerial);
      const int port = activePort.load();
      if (st != lastAdb) std::printf("[adb] %s\n", adb::describe(st));
      // (Re)create the reverse tunnel whenever the device (re)appears, port changes, or disconnected.
      if (st == adb::State::Ready &&
          (lastAdb != adb::State::Ready || port != lastPort || !stats.connected)) {
        if (!adb::ensureReverse(port, activeSerial)) std::printf("[adb] reverse failed\n");
        else lastPort = port;
      }
      lastAdb = st;
      for (int i = 0; i < 40 && g_run; ++i) Sleep(50);  // poll every ~2 s
    }
  });

  Capture cap;
  bool capReady = false, encReady = false;
  bool streamingActive = true;
  bool hasPendingFrame = false;
  MonitorInfo mon;
  auto lastStatus = Clock::now();
  auto nextEncodeTime = Clock::now();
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

    StreamConfig applied;
    if (controlState.consumeApply(applied)) {
      const bool netChanged = applied.port != cfg.port || applied.bindAddress != cfg.bindAddress;
      const bool captureChanged = applied.displayName != cfg.monitorMatch ||
                                  applied.width != cfg.width ||
                                  applied.height != cfg.height ||
                                  applied.fps != cfg.fps;
      const bool encoderChanged = applied.bitrateKbps != cfg.bitrateKbps ||
                                  (applied.codec == "hevc") != cfg.hevc ||
                                  applied.encoder != cfg.encoder;
      const bool audioChanged = applied.audioEnabled != cfg.audioEnabled;

      bool netOk = true;
      if (netChanged) {
        const int oldPort = cfg.port;
        const std::string oldBind = cfg.bindAddress;
        streamReady = false;
        server.stop();
        server.setPort(applied.port);
        server.setBindAddress(applied.bindAddress);
        const bool lanMode = applied.bindAddress != "127.0.0.1";
        server.setAuthToken(token, cfg.tokenRequired || lanMode);
        if (server.start()) {
          cfg.port = applied.port;
          cfg.bindAddress = applied.bindAddress;
          activePort = cfg.port;
          controlState.setActivePort(cfg.port);
          std::printf("[net] rebound listener to %s:%d\n", cfg.bindAddress.c_str(), cfg.port);
        } else {
          netOk = false;
          std::fprintf(stderr, "[net] failed to listen on %s:%d; keeping %s:%d\n",
                       applied.bindAddress.c_str(), applied.port, oldBind.c_str(), oldPort);
          server.setPort(oldPort);
          server.setBindAddress(oldBind);
          server.setAuthToken(token, cfg.tokenRequired || oldBind != "127.0.0.1");
          server.start();
          controlState.setHostNotice("Could not bind " + applied.bindAddress + ":" +
                                     std::to_string(applied.port) + "; kept " + oldBind + ":" +
                                     std::to_string(oldPort) + ".");
        }
      }

      if (captureChanged) {
        cfg.monitorMatch = applied.displayName;
        cfg.width = applied.width;
        cfg.height = applied.height;
        cfg.fps = applied.fps;
        streamFps = cfg.fps;
        streamReady = false;
        capReady = false;
        encReady = false;
        hasPendingFrame = false;
        server.dropClient();
      }
      if (encoderChanged) {
        cfg.bitrateKbps = applied.bitrateKbps;
        cfg.hevc = applied.codec == "hevc";
        cfg.encoder = applied.encoder;
        streamBitrate = cfg.bitrateKbps;
        streamHevc = cfg.hevc;
        streamReady = false;
        encReady = false;
        server.dropClient();
      }
      if (audioChanged) {
        cfg.audioEnabled = applied.audioEnabled;
        audioEnabledFlag = cfg.audioEnabled;
      }
      if (netOk && (captureChanged || encoderChanged || netChanged || audioChanged)) {
        controlState.setHostNotice("Settings applied live.");
      }
      nextEncodeTime = Clock::now();
    }

    switch (controlState.consumeCommand()) {
      case StreamCommand::Start:
        streamingActive = true;
        streamingActiveFlag = true;
        controlState.setStreaming(true);
        if (capReady && encReady) streamReady = true;
        nextEncodeTime = Clock::now();
        break;
      case StreamCommand::Stop:
        streamingActive = false;
        streamingActiveFlag = false;
        streamReady = false;
        hasPendingFrame = false;
        server.dropClient();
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
      const int targetHz = std::max(cfg.displayHz, cfg.fps);
      if (cfg.applyMode && !display::applyMode(mon, cfg.width, cfg.height, targetHz))
        std::printf("[display] could not set %dx%d@%d; using current mode\n",
                    cfg.width, cfg.height, targetHz);
      display::find(cfg.monitorMatch, mon);  // refresh rect after a mode change
      input.setTarget(mon.rect);
      capReady = cap.init(mon.gdiName);
      encReady = false;
      hasPendingFrame = false;
      if (!capReady) { std::printf("[capture] init failed, retrying\n"); Sleep(1000); continue; }
    }
    if (!encReady) {
      // Encode at the captured size so the tablet gets a 1:1 picture.
      // The tablet only learns the size from CONFIG, so make it reconnect if it changed.
      if (server.hasClient() && (streamWidth != cap.width() || streamHeight != cap.height()))
        server.dropClient();
      streamWidth = cap.width();
      streamHeight = cap.height();
      streamFps = cfg.fps;
      streamBitrate = cfg.bitrateKbps;
      streamHevc = cfg.hevc;
      encReady = encoder.init(cap.device(), cap.context(), streamWidth.load(), streamHeight.load(),
                              cfg.fps, cfg.bitrateKbps, cfg.hevc, cfg.encoder);
      if (!encReady) { std::printf("[encoder] init failed, retrying\n"); Sleep(2000); continue; }
      controlState.setActiveEncoder(encoder.activeBackend());
      streamReady = true;
    }

    if (!server.hasClient()) {  // nothing to stream to: don't burn GPU
      hasPendingFrame = false;
      Sleep(50);
    } else {
      server.sendCursor(mon.rect.left, mon.rect.top, mon.rect.right - mon.rect.left,
                        mon.rect.bottom - mon.rect.top);

      const auto frameInterval = std::chrono::microseconds(1'000'000 / std::max(1, cfg.fps));
      UINT waitMs = 16;
      if (hasPendingFrame) {
        const auto remainingUs = std::chrono::duration_cast<std::chrono::microseconds>(
            nextEncodeTime - Clock::now()).count();
        waitMs = remainingUs > 1000 ? static_cast<UINT>(std::min<int64_t>(remainingUs / 1000, 16)) : 0;
      } else {
        waitMs = static_cast<UINT>(std::clamp(1000 / std::max(1, cfg.fps), 4, 16));
      }

      ID3D11Texture2D* tex = nullptr;
      int r = cap.acquire(waitMs, &tex);
      if (r < 0) {  // ACCESS_LOST: resolution change, secure desktop, GPU reset
        std::printf("[capture] lost, re-initializing\n");
        streamReady = false;
        capReady = false;
        hasPendingFrame = false;
        Sleep(200);
        continue;
      }
      if (r == 1) {
        // Capture::acquire already copied the latest image to cap.lastFrame(); release the DXGI
        // swapchain frame immediately so DWM isn't stalled while pacing or encoding.
        tex->Release();
        cap.releaseFrame();
        hasPendingFrame = true;
      }

      const auto encodeNow = Clock::now();
      const bool due = encodeNow >= nextEncodeTime;
      if ((hasPendingFrame && due) || (encoder.keyframePending() && cap.lastFrame())) {
        if (cap.lastFrame()) {
          encodeFrame(cap.lastFrame(), nowUs());
          hasPendingFrame = false;
          if (encodeNow - nextEncodeTime > frameInterval) {
            nextEncodeTime = encodeNow + frameInterval;
          } else {
            nextEncodeTime += frameInterval;
          }
        }
      }
    }

    // --- Diagnostics line, once per second ---
    now = Clock::now();
    if (now - lastStatus >= std::chrono::seconds(1)) {
      auto secs = std::chrono::duration<double>(now - lastStatus).count();
      lastStatus = now;
      uint64_t sent = stats.framesSent, bytes = stats.bytesSent;
      const double fps = (sent - lastSent) / secs;
      const double bitrateKbps = (bytes - lastBytes) * 8 / secs / 1000.0;
      const double rttMs = stats.rttMs.load();
      const uint64_t dropped = stats.framesDropped.load();
      controlState.setConnected(stats.connected);
      controlState.updateTelemetry(fps, bitrateKbps, rttMs, dropped);
      std::printf("[stat] %s | %dx%d | %.0f fps | %.1f Mbps | enc %.1f ms | rtt %.1f ms | dropped %llu\n",
                  stats.connected ? "CONNECTED" : "waiting", streamWidth.load(), streamHeight.load(),
                  fps, bitrateKbps / 1000.0, stats.encodeMs.load(),
                  rttMs, (unsigned long long)dropped);
      lastSent = sent;
      lastBytes = bytes;
    }
  }
  controlState.setStreaming(false);
  controlState.setConnected(false);
  audio.stop();
  server.stop();
  if (adbThread.joinable()) adbThread.join();
  if (guiThread.joinable()) guiThread.join();
  return guiResult.load();
}
