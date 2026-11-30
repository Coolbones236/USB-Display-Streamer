#include "server.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <cstdio>

static uint64_t nowUs() {
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool sendAll(SOCKET s, const uint8_t* p, size_t n) {
  while (n) {
    int r = send(s, (const char*)p, (int)n, 0);
    if (r <= 0) return false;
    p += r;
    n -= r;
  }
  return true;
}

static bool recvAll(SOCKET s, uint8_t* p, size_t n) {
  while (n) {
    int r = recv(s, (char*)p, (int)n, 0);
    if (r <= 0) return false;
    p += r;
    n -= r;
  }
  return true;
}

bool Server::start() {
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa)) return false;
  SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (ls == INVALID_SOCKET) return false;
  BOOL on = TRUE;
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof on);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons((u_short)port_);
  inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);  // adb reverse lands on loopback; never expose to LAN
  if (bind(ls, (sockaddr*)&a, sizeof a) || listen(ls, 1)) { closesocket(ls); return false; }
  listen_ = ls;
  running_ = true;
  acceptThread_ = std::thread(&Server::acceptLoop, this);
  return true;
}

void Server::stop() {
  running_ = false;
  if (listen_ != ~0ull) { closesocket((SOCKET)listen_); listen_ = ~0ull; }
  cv_.notify_all();
  if (acceptThread_.joinable()) acceptThread_.join();
}

void Server::acceptLoop() {
  while (running_) {
    SOCKET c = accept((SOCKET)listen_, nullptr, nullptr);
    if (c == INVALID_SOCKET) { if (running_) Sleep(100); continue; }
    BOOL nd = TRUE;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&nd, sizeof nd);
    int sndbuf = 256 * 1024;  // small kernel buffer so backpressure shows up quickly
    setsockopt(c, SOL_SOCKET, SO_SNDBUF, (const char*)&sndbuf, sizeof sndbuf);

    // Expect HELLO first (we only use it to know the client is speaking our protocol).
    uint8_t hb[proto::kHeaderSize];
    proto::Header h;
    DWORD to = 3000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
    if (!recvAll(c, hb, sizeof hb)) { closesocket(c); continue; }
    std::memcpy(&h, hb, sizeof h);
    if (h.magic != proto::kMagic || h.type != proto::HELLO || h.length > 64) { closesocket(c); continue; }
    std::vector<uint8_t> hello(h.length);
    if (h.length && !recvAll(c, hello.data(), h.length)) { closesocket(c); continue; }
    to = 0;  // blocking reads from here on
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);

    { std::lock_guard<std::mutex> l(mu_); q_.clear(); }
    clientAlive_ = true;
    stats_.connected = true;
    std::printf("[net] client connected\n");

    if (makeConfig) {
      auto cfg = makeConfig();
      enqueue(proto::makeFrame(proto::CONFIG, 0, nowUs(), cfg.data(), (uint32_t)cfg.size()), false);
    }
    if (onClientReady) onClientReady();

    std::thread tx(&Server::senderLoop, this, (uintptr_t)c);
    readerLoop((uintptr_t)c);  // returns on disconnect

    clientAlive_ = false;
    cv_.notify_all();
    tx.join();
    shutdown(c, SD_BOTH);
    closesocket(c);
    stats_.connected = false;
    std::printf("[net] client disconnected\n");
  }
}

void Server::readerLoop(uintptr_t sock) {
  SOCKET s = (SOCKET)sock;
  for (;;) {
    uint8_t hb[proto::kHeaderSize];
    if (!recvAll(s, hb, sizeof hb)) return;
    proto::Header h;
    std::memcpy(&h, hb, sizeof h);
    if (h.magic != proto::kMagic || h.length > (1u << 16)) return;  // desync -> drop connection
    std::vector<uint8_t> payload(h.length);
    if (h.length && !recvAll(s, payload.data(), h.length)) return;

    switch (h.type) {
      case proto::PING:
        enqueue(proto::makeFrame(proto::PONG, 0, nowUs(), payload.data(), h.length), false);
        break;
      case proto::PONG:
        if (h.length == 8) {
          uint64_t t0;
          std::memcpy(&t0, payload.data(), 8);
          stats_.rttMs = (nowUs() - t0) / 1000.0;
        }
        break;
      case proto::REQ_IDR:
        if (onIdrRequest) onIdrRequest();
        break;
      case proto::TOUCH:
        if (touch_ && h.length >= 1) {
          int n = payload[0];
          if ((size_t)n * sizeof(proto::TouchEvent) + 1 <= payload.size()) {
            std::vector<proto::TouchEvent> ev(n);
            std::memcpy(ev.data(), payload.data() + 1, n * sizeof(proto::TouchEvent));
            touch_(ev.data(), n);
          }
        }
        break;
      default: break;
    }
  }
}

void Server::senderLoop(uintptr_t sock) {
  SOCKET s = (SOCKET)sock;
  uint64_t lastPing = 0;
  while (clientAlive_) {
    Item it;
    {
      std::unique_lock<std::mutex> l(mu_);
      cv_.wait_for(l, std::chrono::milliseconds(500), [&] { return !q_.empty() || !clientAlive_; });
      if (!clientAlive_) break;
      if (!q_.empty()) { it = std::move(q_.front()); q_.pop_front(); }
    }
    if (!it.bytes.empty()) {
      if (!sendAll(s, it.bytes.data(), it.bytes.size())) { shutdown(s, SD_BOTH); break; }
      stats_.bytesSent += it.bytes.size();
    }
    uint64_t t = nowUs();
    if (t - lastPing > 1'000'000) {
      lastPing = t;
      auto p = proto::makeFrame(proto::PING, 0, t, (const uint8_t*)&t, 8);
      if (!sendAll(s, p.data(), p.size())) { shutdown(s, SD_BOTH); break; }
    }
  }
}

void Server::enqueue(std::vector<uint8_t>&& frame, bool droppable) {
  std::lock_guard<std::mutex> l(mu_);
  q_.push_back({std::move(frame), droppable});
  cv_.notify_one();
}

void Server::sendVideo(const uint8_t* data, size_t len, bool key, uint64_t ptsUs) {
  if (!clientAlive_) return;
  auto f = proto::makeFrame(proto::VIDEO, key ? (proto::FLAG_KEY | proto::FLAG_PARAMS) : 0, ptsUs,
                            data, (uint32_t)len);
  bool needIdr = false;
  {
    std::lock_guard<std::mutex> l(mu_);
    // Keep at most 2 video frames waiting. If we're over, the decoder can't keep a valid
    // reference chain anyway, so drop all queued delta frames and ask for a fresh IDR.
    size_t videos = 0;
    for (auto& i : q_) videos += i.droppable;
    if (!key && videos >= 2) {
      for (auto it = q_.begin(); it != q_.end();) {
        if (it->droppable) { it = q_.erase(it); stats_.framesDropped++; } else ++it;
      }
      stats_.framesDropped++;  // the frame we were about to enqueue
      needIdr = true;
    } else {
      if (key) {  // a keyframe supersedes anything queued before it
        for (auto it = q_.begin(); it != q_.end();) {
          if (it->droppable) { it = q_.erase(it); stats_.framesDropped++; } else ++it;
        }
      }
      q_.push_back({std::move(f), true});
      stats_.framesSent++;
      cv_.notify_one();
    }
  }
  if (needIdr && onIdrRequest) onIdrRequest();
}
