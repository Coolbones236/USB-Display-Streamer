#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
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
  // Disconnect the current client (it reconnects and receives a fresh CONFIG).
  void dropClient();

  void onTouch(TouchHandler h) { touch_ = std::move(h); }
  void onScroll(ScrollHandler h) { scroll_ = std::move(h); }
  void onKey(KeyHandler h) { key_ = std::move(h); }
  // Called (from the net thread) when a client connects; return the CONFIG payload.
  std::function<std::vector<uint8_t>()> makeConfig;
  std::function<void()> onClientReady;  // client connected -> force an IDR
  std::function<void()> onClientDisconnected;
  std::function<void()> onIdrRequest;   // client asked for a keyframe

  bool hasClient() const { return stats_.connected; }
  // Queue an encoded video frame. Never blocks. Drops the oldest queued frames beyond the limit.
  void sendVideo(const uint8_t* data, size_t len, bool key, uint64_t ptsUs);
  void sendCursor(int monitorX, int monitorY, int width, int height);

 private:
  void acceptLoop();
  void senderLoop(uintptr_t sock);
  void readerLoop(uintptr_t sock);
  void closeClient(uintptr_t sock);
  void enqueue(std::vector<uint8_t>&& frame, bool droppable);
  void enqueueCursor(std::vector<uint8_t>&& frame);

  int port_;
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
  struct Item { std::vector<uint8_t> bytes; bool droppable; };
  std::deque<Item> q_;
  std::atomic<bool> clientAlive_{false};
  std::atomic<uint64_t> clientGeneration_{0};
};
