#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "auth.h"
#include "protocol.h"

struct Stats {
  std::atomic<bool> connected{false};
  std::atomic<uint64_t> framesSent{0}, framesDropped{0}, bytesSent{0};
  std::atomic<double> rttMs{0};
  std::atomic<double> encodeMs{0};
};

// Single-client TCP server. Owns a small send queue that drops stale video when the socket backs up.
class Server {
 public:
  using TouchHandler = std::function<void(const proto::TouchEvent*, int count)>;
  using ScrollHandler = std::function<void(float x, float y, float cursorX, float cursorY)>;
  using KeyHandler = std::function<void(uint8_t kind, uint16_t code, bool down)>;

  Server(int port, Stats& stats) : port_(port), stats_(stats) {}
  ~Server() { stop(); }

  bool start();
  void stop();
  void setPort(int port) { port_ = port; }
  int port() const { return port_; }
  void setBindAddress(const std::string& addr) { bindAddress_ = addr.empty() ? "127.0.0.1" : addr; }
  const std::string& bindAddress() const { return bindAddress_; }
  void setAuthToken(const auth::Token& token, bool required);
  // Forces AES-128-GCM encryption even on loopback (primarily for automated tests).
  void setForceEncryption(bool force) { forceEncryption_ = force; }
  // Disconnect the current client (it reconnects and receives a fresh CONFIG).
  void dropClient();

  void onTouch(TouchHandler h) { touch_ = std::move(h); }
  void onScroll(ScrollHandler h) { scroll_ = std::move(h); }
  void onKey(KeyHandler h) { key_ = std::move(h); }
  // Called (from the net thread) when a client connects; return the CONFIG payload.
  struct NotReadyInfo {
    proto::RejectCode code = proto::ERR_DISPLAY_INIT;
    std::string detail;
  };
  std::function<std::vector<uint8_t>()> makeConfig;
  std::function<NotReadyInfo()> getNotReadyInfo;
  // Called if the client does not support the configured codec but does support the alternate one.
  // Returns true if the host accepted the fallback request and will rebuild the encoder.
  std::function<bool(bool wantHevc)> requestCodecFallback;
  std::function<void(int width, int height, int hz)> onClientDisplayInfo;
  std::function<void(const std::string& peerIp)> onBadToken;
  std::function<void(const std::string&)> onLog;
  std::function<void()> onClientReady;  // client connected -> force an IDR
  std::function<void()> onClientDisconnected;
  std::function<void()> onIdrRequest;   // client asked for a keyframe

  bool hasClient() const { return stats_.connected; }
  // Queue an encoded video frame. Never blocks. Drops the oldest queued frames beyond the limit.
  void sendVideo(const uint8_t* data, size_t len, bool key, uint64_t ptsUs);
  // Queue a PCM16LE audio chunk. Never blocks. Drops oldest audio chunks if congested.
  void sendAudio(uint32_t sampleRate, uint8_t channels, const int16_t* samples,
                 size_t sampleCount, uint64_t ptsUs);
  void sendCursor(int monitorX, int monitorY, int width, int height);

 private:
  void acceptLoop();
  void senderLoop(uintptr_t sock, const auth::AesGcm* txCrypto);
  std::string readerLoop(uintptr_t sock, const auth::AesGcm* rxCrypto);
  void dispatchClientFrame(const proto::Header& h, const std::vector<uint8_t>& payload);
  void closeClient(uintptr_t sock);
  void logLine(const std::string& message) const;
  void sendRejectAndClose(uintptr_t sock, proto::RejectCode code, const std::string& detail);
  void enqueue(std::vector<uint8_t>&& frame, bool droppable);
  void enqueueCursor(std::vector<uint8_t>&& frame);

  int port_;
  std::string bindAddress_ = "127.0.0.1";
  Stats& stats_;
  TouchHandler touch_;
  ScrollHandler scroll_;
  KeyHandler key_;
  uintptr_t listen_ = ~0ull;
  uintptr_t activeClient_ = ~0ull;
  bool wsaStarted_ = false;
  std::atomic<bool> running_{false};
  std::thread acceptThread_;

  std::mutex socketMu_;
  std::mutex mu_;
  std::condition_variable cv_;
  enum class QueueKind : uint8_t { Control, Video, Audio };
  struct Item { std::vector<uint8_t> bytes; QueueKind kind; };
  std::deque<Item> q_;
  std::atomic<bool> clientAlive_{false};
  std::atomic<uint64_t> clientGeneration_{0};

  std::mutex authMu_;
  auth::Token expectedToken_{};
  bool tokenRequired_ = false;
  std::atomic<bool> forceEncryption_{false};

  void* cachedCursor_ = nullptr;
  uint16_t cursorShapeWidth_ = 0;
  uint16_t cursorShapeHeight_ = 0;
  uint16_t cursorHotX_ = 0;
  uint16_t cursorHotY_ = 0;
  std::vector<uint8_t> cursorShape_;
  int cursorLastX_ = -1;
  int cursorLastY_ = -1;
  bool cursorLastVisible_ = false;
  uint64_t cursorPrevGeneration_ = 0;
};
