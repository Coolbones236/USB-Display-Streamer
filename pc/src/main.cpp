#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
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
static std::atomic<bool> g_shutdownComplete{false};

static void sleepInterruptible(int totalMs) {
  for (int elapsed = 0; elapsed < totalMs && g_run.load(std::memory_order_acquire); elapsed += 50) {
    Sleep(50);
  }
}

static uint64_t nowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}

#ifndef USB_DISPLAY_VERSION
#define USB_DISPLAY_VERSION "1.0.0"
#endif

static void printMonitors() {
  for (auto& m : display::list()) {
    std::wprintf(L"%s  \"%s\"  %s%s  rect=(%ld,%ld)-(%ld,%ld)\n", m.gdiName.c_str(),
                 m.deviceString.c_str(), m.attached ? L"attached" : L"detached",
                 m.primary ? L" primary" : L"", m.rect.left, m.rect.top, m.rect.right, m.rect.bottom);
  }
}

static std::filesystem::path executableDir() {
  char path[MAX_PATH * 4]{};
  const DWORD len = GetModuleFileNameA(nullptr, path, sizeof(path));
  if (len == 0 || len >= sizeof(path)) return {};
  return std::filesystem::path(std::string(path, len)).parent_path();
}

static std::string findLocalApk() {
  const auto exeDir = executableDir();
  if (exeDir.empty()) return {};
  const std::filesystem::path candidates[] = {
      exeDir / "app-release.apk",
      exeDir / "app-debug.apk",
      exeDir.parent_path().parent_path() / "android" / "app" / "build" / "outputs" / "apk" /
          "debug" / "app-debug.apk",
  };
  std::error_code ec;
  for (const auto& candidate : candidates) {
    if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
      return candidate.string();
    }
  }
  return {};
}

int main(int argc, char** argv) {
  std::string cfgPath = "config.ini";
  bool explicitConfig = false;
  bool startMinimized = false;
  std::string requestedSerial;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--version")) {
      std::printf("usb-display %s\n", USB_DISPLAY_VERSION);
      return 0;
    }
    if (!std::strcmp(argv[i], "--list")) { printMonitors(); return 0; }
    if (!std::strcmp(argv[i], "--minimized")) { startMinimized = true; continue; }
    if (!std::strcmp(argv[i], "--config") && i + 1 < argc) {
      cfgPath = argv[++i];
      explicitConfig = true;
    }
    if (!std::strcmp(argv[i], "--serial") && i + 1 < argc) requestedSerial = argv[++i];
  }
  // Enforce strictly one active instance via an OS-level named mutex so a second launch
  // focuses the existing window instead of spawning a duplicate or colliding on the TCP port.
  HANDLE instanceMutex =
      CreateMutexW(nullptr, TRUE, L"Local\\ObinyxLabs.UsbDisplayStreamer.SingleInstance");
  if (instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
    for (int i = 0; i < 10; ++i) {
      if (gui_win32::focusExistingWindow()) break;
      Sleep(50);
    }
    CloseHandle(instanceMutex);
    return 0;
  }
  struct MutexGuard {
    HANDLE h = nullptr;
    ~MutexGuard() {
      if (h) {
        ReleaseMutex(h);
        CloseHandle(h);
      }
    }
  } instanceGuard{instanceMutex};

  if (gui_win32::focusExistingWindow()) return 0;

  if (!explicitConfig) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(cfgPath, ec) || ec) {
      const auto besideExe = executableDir() / "config.ini";
      if (std::filesystem::is_regular_file(besideExe, ec) && !ec) {
        cfgPath = besideExe.string();
      }
    }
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
                            cfg.audioEnabled, cfg.matchTabletMode, cfg.moveWindowsOnStop};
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
  cfg.matchTabletMode = streamConfig.matchTabletMode;
  cfg.moveWindowsOnStop = streamConfig.moveWindowsOnStop;

  SetConsoleCtrlHandler(
      [](DWORD ctrlType) -> BOOL {
        g_run.store(false, std::memory_order_release);
        adb::cancelPending();
        if (ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_LOGOFF_EVENT ||
            ctrlType == CTRL_SHUTDOWN_EVENT) {
          for (int i = 0; i < 40 && !g_shutdownComplete.load(std::memory_order_acquire); ++i) {
            Sleep(50);
          }
        }
        return TRUE;
      },
      TRUE);
  // Per-monitor DPI awareness so monitor rects and injected coordinates are real pixels.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  Stats stats;
  HostControlState controlState;
  controlState.setStreaming(true);
  controlState.setMoveWindowsOnStop(cfg.moveWindowsOnStop);
  controlState.setActivePort(cfg.port);

  std::mutex logPrintMu;
  auto logEvent = [&](const std::string& msg) {
    {
      std::lock_guard<std::mutex> lk(logPrintMu);
      std::printf("%s\n", msg.c_str());
      std::fflush(stdout);
    }
    controlState.appendLog(msg);
  };

  std::mutex initStatusMu;
  std::string initStatus = "initializing virtual display/capture/encoder";
  auto setInitStatus = [&](const std::string& status) {
    std::lock_guard<std::mutex> lk(initStatusMu);
    initStatus = status;
  };
  auto getInitStatus = [&]() -> std::string {
    std::lock_guard<std::mutex> lk(initStatusMu);
    return initStatus;
  };

  Server server(cfg.port, stats);
  server.setBindAddress(cfg.bindAddress);
  server.onLog = logEvent;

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
      logEvent("[auth] forcing pairing token because bind_address is " + cfg.bindAddress);
    }
    logEvent("[auth] pairing token loaded (" + tokenPath + ", token=" + auth::maskToken(token) + ")");
  } else {
    auth::loadOrCreateToken(tokenPath, token, tokenHex, tokenError);
    server.setAuthToken({}, false);
    logEvent("[auth] WARNING: pairing token disabled (token_required = false)");
  }

  Encoder encoder;
  std::atomic<int> streamWidth{cfg.width}, streamHeight{cfg.height};
  std::atomic<int> streamFps{cfg.fps}, streamBitrate{cfg.bitrateKbps}, activePort{cfg.port};
  std::atomic<bool> streamHevc{cfg.hevc};
  std::atomic<bool> streamReady{false};
  std::atomic<bool> streamingActiveFlag{true};
  std::atomic<bool> audioEnabledFlag{cfg.audioEnabled};
  std::atomic<bool> suppressRescueOnDrop{false};
  std::mutex rescueMu;
  std::mutex monitorMatchMu;
  std::string sharedMonitorMatch = cfg.monitorMatch;
  auto rescueVirtualDisplayWindows = [&](const char* reason) {
    if (!controlState.moveWindowsOnStop()) return;
    std::lock_guard<std::mutex> lk(rescueMu);
    std::string matchCopy;
    {
      std::lock_guard<std::mutex> mk(monitorMatchMu);
      matchCopy = sharedMonitorMatch;
    }
    MonitorInfo virtualMon;
    if (!display::find(matchCopy, virtualMon)) return;
    const int moved = display::moveWindowsToPrimary(virtualMon);
    if (moved > 0) {
      logEvent("[display] moved " + std::to_string(moved) +
               (moved == 1 ? " window" : " windows") +
               " from virtual display back to primary monitor (" + reason + ")");
    }
  };
  std::atomic<int> requestedCodecOverride{-1};  // -1 none, 0 h264, 1 hevc
  std::atomic<bool> rePairRequested{false};
  std::atomic<int> tabletDisplayW{0}, tabletDisplayH{0}, tabletDisplayHz{0};
  std::atomic<bool> tabletDisplayPending{false};
  std::atomic<bool> resetAdaptiveBitrate{false};
  InputInjector input;
  if (cfg.inputEnabled && !input.init()) logEvent("[input] touch/pen injection unavailable");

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
  server.getNotReadyInfo = [&]() -> Server::NotReadyInfo {
    if (!streamingActiveFlag.load()) {
      return {proto::ERR_SERVER_STOPPED, "streaming is stopped on PC"};
    }
    return {proto::ERR_DISPLAY_INIT, getInitStatus()};
  };
  server.requestCodecFallback = [&](bool wantHevc) -> bool {
    requestedCodecOverride.store(wantHevc ? 1 : 0, std::memory_order_release);
    return true;
  };
  server.onBadToken = [&](const std::string& peerIp) {
    // Auto-heal stale/missing tokens for USB-connected tablets (loopback via adb reverse).
    if (peerIp == "127.0.0.1") {
      rePairRequested.store(true, std::memory_order_release);
    }
  };
  server.onClientDisplayInfo = [&](int width, int height, int hz) {
    tabletDisplayW.store(width, std::memory_order_release);
    tabletDisplayH.store(height, std::memory_order_release);
    tabletDisplayHz.store(hz, std::memory_order_release);
    tabletDisplayPending.store(true, std::memory_order_release);
  };
  server.onClientReady = [&] {
    suppressRescueOnDrop.store(false, std::memory_order_release);
    resetAdaptiveBitrate.store(true, std::memory_order_release);
    encoder.requestKeyframe();
  };
  server.onClientDisconnected = [&] {
    input.releaseAll();
    if (!suppressRescueOnDrop.exchange(false, std::memory_order_acq_rel)) {
      rescueVirtualDisplayWindows("client disconnected");
    }
  };
  server.onIdrRequest = [&] { encoder.requestKeyframe(); };
  server.onTouch([&](const proto::TouchEvent* e, int n) { if (cfg.inputEnabled) input.handle(e, n); });
  server.onScroll([&](float x, float y, float cx, float cy) {
    if (cfg.inputEnabled) input.scroll(x, y, cx, cy);
  });
  server.onKey([&](uint8_t kind, uint16_t code, bool down) { if (cfg.inputEnabled) input.key(kind, code, down); });
  if (!server.start()) {
    std::fprintf(stderr, "Cannot listen on %s:%d (port may already be in use)\n",
                 cfg.bindAddress.c_str(), cfg.port);
    return 1;
  }
  logEvent("[net] listening on " + cfg.bindAddress + ":" + std::to_string(cfg.port));

  AudioCapture audio;
  audio.start(
      [&] {
        return g_run.load() && streamingActiveFlag.load() && audioEnabledFlag.load() &&
               server.hasClient();
      },
      [&](uint32_t sampleRate, uint8_t channels, const int16_t* samples, size_t sampleCount) {
        server.sendAudio(sampleRate, channels, samples, sampleCount, nowUs());
      });

  std::atomic<int> guiResult{0};
  std::thread guiThread;
  try {
    guiThread = std::thread([&] {
      guiResult = gui_win32::run(cfgPath, streamConfig, controlState, g_run, tokenHex,
                                 startMinimized);
    });
  } catch (const std::system_error& e) {
    std::fprintf(stderr, "Cannot start control window: %s\n", e.what());
    audio.stop();
    server.stop();
    return 1;
  }

  // `adb` can take seconds to answer, so it is supervised off the capture/encode thread.
  // Handles plug-and-play reverse tunnel setup, optional first-time APK install, automatic
  // viewer launch with the pairing token, and automatic token re-push on USB auth mismatch.
  std::thread adbThread([&] {
    adb::State lastAdb = adb::State::NoAdb;
    int lastPort = -1;
    std::string activeSerial;
    std::string lastSerial;
    bool autoLaunchedForSession = false;
    bool triedApkInstall = false;
    auto readySince = Clock::now();
    auto lastAutoLaunch = Clock::now() - std::chrono::seconds(60);

    while (g_run) {
      const auto st = adb::deviceState(requestedSerial, activeSerial);
      const int port = activePort.load();
      if (st != lastAdb) logEvent(std::string("[adb] ") + adb::describe(st));

      if (st == adb::State::Ready) {
        const bool newDevice = (activeSerial != lastSerial);
        const bool portChanged = (port != lastPort);
        if (newDevice || portChanged) {
          lastSerial = activeSerial;
          autoLaunchedForSession = false;
          if (newDevice) triedApkInstall = false;
          readySince = Clock::now();
        }

        // (Re)create the reverse tunnel whenever the device (re)appears, port changes, or disconnected.
        if (lastAdb != adb::State::Ready || portChanged || !stats.connected) {
          if (!adb::ensureReverse(port, activeSerial)) {
            logEvent("[adb] reverse failed");
          } else if (portChanged || lastAdb != adb::State::Ready) {
            lastPort = port;
            logEvent("[adb] reverse tunnel active (tcp:" + std::to_string(port) + ")");
          }
        }

        if (stats.connected) {
          autoLaunchedForSession = true;
          rePairRequested.store(false, std::memory_order_release);
        } else if (cfg.autoLaunchViewer && streamingActiveFlag.load() && streamReady.load()) {
          const auto now = Clock::now();
          const bool badTokenHeal =
              rePairRequested.exchange(false, std::memory_order_acq_rel) &&
              (now - lastAutoLaunch >= std::chrono::seconds(10));
          const bool initialAutoLaunch =
              !autoLaunchedForSession && (now - readySince >= std::chrono::milliseconds(1500));

          if (badTokenHeal || initialAutoLaunch) {
            bool installed = adb::isAppInstalled(activeSerial);
            if (!installed && !triedApkInstall) {
              triedApkInstall = true;
              const std::string apk = findLocalApk();
              if (!apk.empty()) {
                logEvent("[adb] viewer app not found on tablet; installing " + apk);
                std::string installOut;
                if (adb::installApk(activeSerial, apk, installOut)) {
                  logEvent("[adb] viewer APK installed successfully");
                  installed = true;
                } else {
                  logEvent("[adb] could not install viewer APK automatically");
                }
              } else {
                logEvent("[adb] USB Display viewer app is not installed on tablet");
              }
            }
            if (installed) {
              if (badTokenHeal) {
                logEvent("[adb] pairing token mismatch over USB; pushing fresh token to tablet...");
              } else {
                logEvent("[adb] auto-launching USB Display viewer on tablet (port " +
                         std::to_string(port) + ")...");
              }
              std::string launchOut;
              if (adb::launchViewer(activeSerial, port, "127.0.0.1", tokenHex, launchOut)) {
                logEvent("[adb] tablet viewer launched and paired");
              } else {
                logEvent("[adb] could not launch viewer on tablet");
              }
            }
            autoLaunchedForSession = true;
            lastAutoLaunch = Clock::now();
          }
        }
      } else {
        if (!lastSerial.empty()) {
          lastSerial.clear();
          lastPort = -1;
          autoLaunchedForSession = false;
          triedApkInstall = false;
        }
      }

      lastAdb = st;
      for (int i = 0; i < 20 && g_run; ++i) Sleep(50);  // poll every ~1 s for snappy plug-and-play
    }

    if (!lastSerial.empty() && lastPort > 0) {
      adb::removeReverse(lastPort, lastSerial);
    }
  });

  Capture cap;
  bool capReady = false, encReady = false;
  bool streamingActive = true;
  bool hasPendingFrame = false;
  int effectiveFps = cfg.fps;
  int dynamicBitrateKbps = cfg.bitrateKbps;
  uint64_t lastDropped = 0;
  int cleanBitrateTicks = 0;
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
      logEvent("[encoder] error, restarting encoder");
      setInitStatus("encoder error; restarting encoder");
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
                                  applied.fps != cfg.fps ||
                                  applied.matchTabletMode != cfg.matchTabletMode;
      const bool encoderChanged = applied.bitrateKbps != cfg.bitrateKbps ||
                                  (applied.codec == "hevc") != cfg.hevc ||
                                  applied.encoder != cfg.encoder;
      const bool audioChanged = applied.audioEnabled != cfg.audioEnabled;
      const bool moveWindowsChanged = applied.moveWindowsOnStop != cfg.moveWindowsOnStop;

      bool netOk = true;
      if (netChanged) {
        const int oldPort = cfg.port;
        const std::string oldBind = cfg.bindAddress;
        streamReady = false;
        suppressRescueOnDrop.store(true, std::memory_order_release);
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
          logEvent("[net] rebound listener to " + cfg.bindAddress + ":" + std::to_string(cfg.port));
        } else {
          netOk = false;
          logEvent("[net] failed to listen on " + applied.bindAddress + ":" +
                   std::to_string(applied.port) + "; keeping " + oldBind + ":" +
                   std::to_string(oldPort));
          server.setPort(oldPort);
          server.setBindAddress(oldBind);
          server.setAuthToken(token, cfg.tokenRequired || oldBind != "127.0.0.1");
          server.start();
          controlState.setHostNotice("Could not bind " + applied.bindAddress + ":" +
                                     std::to_string(applied.port) + "; kept " + oldBind + ":" +
                                     std::to_string(oldPort) + ".");
        }
        if (!captureChanged && !encoderChanged && capReady && encReady && streamingActive) {
          streamReady = true;
        }
      }

      if (captureChanged) {
        cfg.monitorMatch = applied.displayName;
        {
          std::lock_guard<std::mutex> mk(monitorMatchMu);
          sharedMonitorMatch = cfg.monitorMatch;
        }
        cfg.width = applied.width;
        cfg.height = applied.height;
        cfg.fps = applied.fps;
        cfg.matchTabletMode = applied.matchTabletMode;
        streamFps = cfg.fps;
        streamReady = false;
        capReady = false;
        encReady = false;
        hasPendingFrame = false;
        suppressRescueOnDrop.store(true, std::memory_order_release);
        server.dropClient();
      }
      if (encoderChanged) {
        cfg.bitrateKbps = applied.bitrateKbps;
        cfg.hevc = applied.codec == "hevc";
        cfg.encoder = applied.encoder;
        dynamicBitrateKbps = cfg.bitrateKbps;
        cleanBitrateTicks = 0;
        streamBitrate = cfg.bitrateKbps;
        streamHevc = cfg.hevc;
        streamReady = false;
        encReady = false;
        suppressRescueOnDrop.store(true, std::memory_order_release);
        server.dropClient();
      }
      if (audioChanged) {
        cfg.audioEnabled = applied.audioEnabled;
        audioEnabledFlag = cfg.audioEnabled;
      }
      if (moveWindowsChanged) {
        cfg.moveWindowsOnStop = applied.moveWindowsOnStop;
        controlState.setMoveWindowsOnStop(cfg.moveWindowsOnStop);
      }
      if (netOk && (captureChanged || encoderChanged || netChanged || audioChanged ||
                    moveWindowsChanged)) {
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
        suppressRescueOnDrop.store(true, std::memory_order_release);
        server.dropClient();
        controlState.setStreaming(false);
        controlState.setConnected(false);
        rescueVirtualDisplayWindows("stream stopped");
        break;
      case StreamCommand::None:
        break;
    }

    const int codecOverride = requestedCodecOverride.exchange(-1, std::memory_order_acq_rel);
    if (codecOverride == 0 || codecOverride == 1) {
      const bool nextHevc = (codecOverride == 1);
      if (cfg.hevc != nextHevc) {
        cfg.hevc = nextHevc;
        streamHevc = nextHevc;
        streamReady = false;
        encReady = false;
        setInitStatus(std::string("switching encoder codec to ") + (nextHevc ? "hevc" : "h264"));
        logEvent(std::string("[encoder] switching codec to ") + (nextHevc ? "hevc" : "h264") +
                 " to match tablet decoder capabilities");
      }
    }

    if (tabletDisplayPending.exchange(false, std::memory_order_acq_rel) &&
        cfg.matchTabletMode && capReady) {
      const int tw = tabletDisplayW.load(std::memory_order_acquire);
      const int th = tabletDisplayH.load(std::memory_order_acquire);
      const int thz = tabletDisplayHz.load(std::memory_order_acquire);
      if (tw > 0 && th > 0 && (tw != cap.width() || th != cap.height())) {
        int appliedW = 0, appliedH = 0, appliedHz = 0;
        if (display::applyBestMode(mon, tw, th, thz, appliedW, appliedH, appliedHz)) {
          if (appliedW != cap.width() || appliedH != cap.height()) {
            logEvent("[display] matched tablet " + std::to_string(tw) + "x" +
                     std::to_string(th) + "@" + std::to_string(thz) + "Hz -> " +
                     std::to_string(appliedW) + "x" + std::to_string(appliedH) + "@" +
                     std::to_string(appliedHz) + "Hz");
            streamReady = false;
            capReady = false;
            encReady = false;
            hasPendingFrame = false;
            suppressRescueOnDrop.store(true, std::memory_order_release);
            server.dropClient();
          }
        }
      }
    }

    if (!streamingActive) {
      Sleep(50);
      continue;
    }

    // --- Make sure the virtual monitor, capture and encoder exist ---
    if (!capReady) {
      if (!display::find(cfg.monitorMatch, mon)) {
        const std::string msg = "no attached monitor matching \"" + cfg.monitorMatch + "\" (run --list)";
        setInitStatus(msg);
        logEvent("[display] " + msg);
        sleepInterruptible(1000);
        continue;
      }
      const int wantW = (cfg.matchTabletMode && tabletDisplayW.load() > 0)
                            ? tabletDisplayW.load()
                            : cfg.width;
      const int wantH = (cfg.matchTabletMode && tabletDisplayH.load() > 0)
                            ? tabletDisplayH.load()
                            : cfg.height;
      const int wantHz = (cfg.matchTabletMode && tabletDisplayHz.load() > 0)
                             ? tabletDisplayHz.load()
                             : std::max(cfg.displayHz, cfg.fps);
      bool modeApplied = true;
      int appliedW = 0, appliedH = 0, appliedHz = 0;
      if (cfg.applyMode) {
        modeApplied = cfg.matchTabletMode
                          ? display::applyBestMode(mon, wantW, wantH, wantHz, appliedW, appliedH,
                                                   appliedHz)
                          : display::applyMode(mon, wantW, wantH, wantHz);
      }
      display::find(cfg.monitorMatch, mon);  // refresh rect & active refreshHz after mode attempt
      const int activeW = std::max(2, static_cast<int>(mon.rect.right - mon.rect.left));
      const int activeH = std::max(2, static_cast<int>(mon.rect.bottom - mon.rect.top));
      const int activeHz = mon.refreshHz > 0 ? mon.refreshHz : cfg.fps;
      effectiveFps = std::clamp(cfg.fps, 1, std::max(1, activeHz));
      if (!modeApplied) {
        logEvent("[display] could not set " + std::to_string(wantW) + "x" +
                 std::to_string(wantH) + "@" + std::to_string(wantHz) +
                 "; adopting active mode " + std::to_string(activeW) + "x" +
                 std::to_string(activeH) + "@" + std::to_string(activeHz) + "Hz (streaming at " +
                 std::to_string(effectiveFps) + " fps)");
      } else {
        logEvent("[display] active mode " + std::to_string(activeW) + "x" +
                 std::to_string(activeH) + "@" + std::to_string(activeHz) + "Hz");
      }
      std::string gapWarning;
      if (display::hasMonitorGap(mon, gapWarning)) {
        logEvent("[display] NOTE: " + gapWarning);
      }
      input.setTarget(mon.rect);
      capReady = cap.init(mon.gdiName);
      encReady = false;
      hasPendingFrame = false;
      if (!capReady) {
        setInitStatus("DXGI Desktop Duplication capture init failed");
        logEvent("[capture] init failed, retrying");
        sleepInterruptible(1000);
        continue;
      }
    }
    if (!encReady) {
      // Encode at the captured size (rounded down to even pixels for NV12 if ever odd) so the
      // tablet gets a 1:1 picture matching the active desktop mode.
      const int encWidth = std::max(2, cap.width() & ~1);
      const int encHeight = std::max(2, cap.height() & ~1);
      if (encWidth != cap.width() || encHeight != cap.height()) {
        logEvent("[encoder] clamping odd capture dimensions " + std::to_string(cap.width()) + "x" +
                 std::to_string(cap.height()) + " to even NV12 size " + std::to_string(encWidth) +
                 "x" + std::to_string(encHeight));
      }
      // The tablet only learns the size from CONFIG, so make it reconnect if it changed.
      if (server.hasClient() && (streamWidth != encWidth || streamHeight != encHeight)) {
        suppressRescueOnDrop.store(true, std::memory_order_release);
        server.dropClient();
      }
      streamWidth = encWidth;
      streamHeight = encHeight;
      streamFps = effectiveFps;
      streamBitrate = cfg.bitrateKbps;
      streamHevc = cfg.hevc;
      encReady = encoder.init(cap.device(), cap.context(), encWidth, encHeight,
                              effectiveFps, cfg.bitrateKbps, cfg.hevc, cfg.encoder);
      if (!encReady) {
        setInitStatus(std::string("failed to initialize ") + (cfg.hevc ? "HEVC" : "H.264") +
                      " video encoder (backend=" + cfg.encoder + ")");
        logEvent("[encoder] init failed, retrying");
        sleepInterruptible(2000);
        continue;
      }
      controlState.setActiveEncoder(encoder.activeBackend());
      setInitStatus("ready");
      logEvent("[encoder] ready: " + encoder.activeBackend() + " " + std::to_string(encWidth) +
               "x" + std::to_string(encHeight) + "@" + std::to_string(effectiveFps) + "fps");
      streamReady = true;
    }

    if (!server.hasClient()) {  // nothing to stream to: don't burn GPU
      hasPendingFrame = false;
      Sleep(50);
    } else {
      server.sendCursor(mon.rect.left, mon.rect.top, mon.rect.right - mon.rect.left,
                        mon.rect.bottom - mon.rect.top);

      const auto frameInterval = std::chrono::microseconds(1'000'000 / std::max(1, effectiveFps));
      UINT waitMs = 16;
      if (hasPendingFrame) {
        const auto remainingUs = std::chrono::duration_cast<std::chrono::microseconds>(
            nextEncodeTime - Clock::now()).count();
        waitMs = remainingUs > 1000 ? static_cast<UINT>(std::min<int64_t>(remainingUs / 1000, 16)) : 0;
      } else {
        waitMs = static_cast<UINT>(std::clamp(1000 / std::max(1, effectiveFps), 4, 16));
      }

      ID3D11Texture2D* tex = nullptr;
      int r = cap.acquire(waitMs, &tex);
      if (r < 0) {  // ACCESS_LOST: resolution change, secure desktop, GPU reset
        setInitStatus("DXGI capture lost; re-initializing");
        logEvent("[capture] lost, re-initializing");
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

      // If the virtual display is idle on connect, grab an immediate GDI baseline frame so the
      // tablet shows the desktop wallpaper right away instead of waiting for a window move.
      if (encoder.keyframePending() && !cap.lastFrame()) {
        cap.captureBaselineFromGdi(mon.rect);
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
      if (capReady) {
        MonitorInfo freshMon;
        if (display::find(cfg.monitorMatch, freshMon) &&
            (freshMon.rect.left != mon.rect.left || freshMon.rect.top != mon.rect.top ||
             freshMon.rect.right != mon.rect.right || freshMon.rect.bottom != mon.rect.bottom)) {
          mon.rect = freshMon.rect;
          mon.refreshHz = freshMon.refreshHz;
          input.setTarget(mon.rect);
          logEvent("[display] monitor layout updated: rect=(" + std::to_string(mon.rect.left) +
                   "," + std::to_string(mon.rect.top) + ")-(" + std::to_string(mon.rect.right) +
                   "," + std::to_string(mon.rect.bottom) + ")");
        }
      }
      auto secs = std::chrono::duration<double>(now - lastStatus).count();
      lastStatus = now;
      uint64_t sent = stats.framesSent, bytes = stats.bytesSent;
      const double fps = (sent - lastSent) / secs;
      const double bitrateKbps = (bytes - lastBytes) * 8 / secs / 1000.0;
      const double rttMs = stats.rttMs.load();
      const uint64_t dropped = stats.framesDropped.load();
      if (resetAdaptiveBitrate.exchange(false, std::memory_order_acq_rel)) {
        dynamicBitrateKbps = cfg.bitrateKbps;
        cleanBitrateTicks = 0;
        lastDropped = dropped;
        if (encReady) encoder.setBitrate(dynamicBitrateKbps);
      } else if (stats.connected && encReady) {
        const uint64_t deltaDropped = dropped >= lastDropped ? (dropped - lastDropped) : 0;
        if (deltaDropped >= 3) {
          cleanBitrateTicks = 0;
          const int minBitrate = std::max(1000, (cfg.bitrateKbps * 40) / 100);
          const int nextBitrate = std::max(minBitrate, (dynamicBitrateKbps * 80) / 100);
          if (nextBitrate < dynamicBitrateKbps) {
            dynamicBitrateKbps = nextBitrate;
            encoder.setBitrate(dynamicBitrateKbps);
            logEvent("[encoder] congestion (" + std::to_string(deltaDropped) +
                     " dropped); stepping bitrate to " + std::to_string(dynamicBitrateKbps) +
                     " kbps");
          }
        } else if (deltaDropped == 0 && dynamicBitrateKbps < cfg.bitrateKbps) {
          if (++cleanBitrateTicks >= 3) {
            cleanBitrateTicks = 0;
            dynamicBitrateKbps = std::min(cfg.bitrateKbps, (dynamicBitrateKbps * 115) / 100);
            encoder.setBitrate(dynamicBitrateKbps);
            logEvent("[encoder] link recovered; raising bitrate to " +
                     std::to_string(dynamicBitrateKbps) + " kbps");
          }
        }
      }
      lastDropped = dropped;
      controlState.setConnected(stats.connected);
      controlState.updateTelemetry(fps, bitrateKbps, rttMs, dropped);
      {
        std::lock_guard<std::mutex> lk(logPrintMu);
        std::printf("[stat] %s | %dx%d | %.0f fps | %.1f Mbps | enc %.1f ms | rtt %.1f ms | dropped %llu\n",
                    stats.connected ? "CONNECTED" : "waiting", streamWidth.load(), streamHeight.load(),
                    fps, bitrateKbps / 1000.0, stats.encodeMs.load(),
                    rttMs, (unsigned long long)dropped);
        std::fflush(stdout);
      }
      lastSent = sent;
      lastBytes = bytes;
    }
  }
  controlState.setStreaming(false);
  controlState.setConnected(false);
  adb::cancelPending();
  suppressRescueOnDrop.store(true, std::memory_order_release);
  server.stop();  // Release the TCP port immediately on close.
  audio.stop();
  rescueVirtualDisplayWindows("application closing");
  if (adbThread.joinable()) adbThread.join();
  if (guiThread.joinable()) guiThread.join();
  g_shutdownComplete.store(true, std::memory_order_release);
  return guiResult.load();
}
