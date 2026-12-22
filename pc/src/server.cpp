#include "server.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <sstream>
#include <vector>

static uint64_t nowUs() {
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

static bool validTouch(const proto::TouchEvent& e) {
  return e.action <= proto::HOVER && e.tool <= proto::MOUSE &&
      std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.pressure) &&
      std::isfinite(e.tilt_x) && std::isfinite(e.tilt_y) &&
      e.x >= 0.f && e.x <= 1.f && e.y >= 0.f && e.y <= 1.f &&
      e.pressure >= 0.f && e.pressure <= 1.f &&
      e.tilt_x >= -90.f && e.tilt_x <= 90.f && e.tilt_y >= -90.f && e.tilt_y <= 90.f;
}

static bool readCursorShape(HCURSOR cursor, uint16_t& width, uint16_t& height,
                            uint16_t& hotX, uint16_t& hotY,
                            std::vector<uint8_t>& rgba) {
  ICONINFO icon{};
  if (!GetIconInfo(cursor, &icon)) return false;
  hotX = (uint16_t)std::min<DWORD>(icon.xHotspot, 65535);
  hotY = (uint16_t)std::min<DWORD>(icon.yHotspot, 65535);
  BITMAP bitmap{};
  bool ok = icon.hbmColor && GetObject(icon.hbmColor, sizeof(bitmap), &bitmap) == sizeof(bitmap);
  if (ok && bitmap.bmWidth > 0 && bitmap.bmHeight > 0 &&
      bitmap.bmWidth <= 256 && bitmap.bmHeight <= 256) {
    width = (uint16_t)bitmap.bmWidth;
    height = (uint16_t)bitmap.bmHeight;
    hotX = std::min<uint16_t>(hotX, width - 1);
    hotY = std::min<uint16_t>(hotY, height - 1);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -(LONG)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> bgra((size_t)width * height * 4);
    HDC dc = GetDC(nullptr);
    ok = dc && GetDIBits(dc, icon.hbmColor, 0, height, bgra.data(), &info, DIB_RGB_COLORS) == height;
    if (dc) ReleaseDC(nullptr, dc);
    if (ok) {
      rgba.resize(bgra.size());
      bool hasAlpha = false;
      for (size_t i = 3; i < bgra.size(); i += 4) hasAlpha |= bgra[i] != 0;
      std::vector<uint8_t> andMask;
      bool hasAndMask = false;
      if (!hasAlpha && icon.hbmMask) {
        struct MaskInfo {
          BITMAPINFOHEADER header;
          RGBQUAD colors[2];
        } maskInfo{};
        maskInfo.header.biSize = sizeof(BITMAPINFOHEADER);
        maskInfo.header.biWidth = width;
        maskInfo.header.biHeight = -(LONG)height;
        maskInfo.header.biPlanes = 1;
        maskInfo.header.biBitCount = 1;
        maskInfo.header.biCompression = BI_RGB;
        maskInfo.colors[1] = {255, 255, 255, 0};
        const size_t stride = ((width + 31) / 32) * 4;
        andMask.resize(stride * height);
        HDC maskDc = GetDC(nullptr);
        hasAndMask = maskDc &&
            GetDIBits(maskDc, icon.hbmMask, 0, height, andMask.data(),
                      reinterpret_cast<BITMAPINFO*>(&maskInfo), DIB_RGB_COLORS) == height;
        if (maskDc) ReleaseDC(nullptr, maskDc);
      }
      for (size_t i = 0; i < bgra.size(); i += 4) {
        rgba[i] = bgra[i + 2];
        rgba[i + 1] = bgra[i + 1];
        rgba[i + 2] = bgra[i];
        if (hasAlpha) rgba[i + 3] = bgra[i + 3];
        else if (hasAndMask) {
          size_t pixel = i / 4;
          size_t row = pixel / width, col = pixel % width;
          bool transparent = (andMask[row * (((width + 31) / 32) * 4) + col / 8] & (0x80 >> (col % 8))) != 0;
          rgba[i + 3] = transparent ? 0 : 255;
        } else rgba[i + 3] = 255;
      }
    }
  } else if (icon.hbmMask && GetObject(icon.hbmMask, sizeof(bitmap), &bitmap) == sizeof(bitmap) &&
             bitmap.bmWidth > 0 && bitmap.bmWidth <= 256 &&
             bitmap.bmHeight >= 2 && (bitmap.bmHeight % 2) == 0 &&
             (bitmap.bmHeight / 2) <= 256) {
    // Monochrome/XOR cursor (e.g. Windows I-beam text cursor): top half is AND mask, bottom is XOR.
    width = static_cast<uint16_t>(bitmap.bmWidth);
    height = static_cast<uint16_t>(bitmap.bmHeight / 2);
    hotX = std::min<uint16_t>(hotX, width - 1);
    hotY = std::min<uint16_t>(hotY, height - 1);
    struct MaskInfo {
      BITMAPINFOHEADER header;
      RGBQUAD colors[2];
    } maskInfo{};
    maskInfo.header.biSize = sizeof(BITMAPINFOHEADER);
    maskInfo.header.biWidth = width;
    maskInfo.header.biHeight = -(LONG)(height * 2);
    maskInfo.header.biPlanes = 1;
    maskInfo.header.biBitCount = 1;
    maskInfo.header.biCompression = BI_RGB;
    maskInfo.colors[1] = {255, 255, 255, 0};
    const size_t stride = ((width + 31) / 32) * 4;
    std::vector<uint8_t> masks(stride * height * 2);
    HDC maskDc = GetDC(nullptr);
    ok = maskDc && GetDIBits(maskDc, icon.hbmMask, 0, height * 2, masks.data(),
                             reinterpret_cast<BITMAPINFO*>(&maskInfo), DIB_RGB_COLORS) == height * 2;
    if (maskDc) ReleaseDC(nullptr, maskDc);
    if (ok) {
      rgba.assign((size_t)width * height * 4, 0);
      std::vector<uint8_t> inverted((size_t)width * height, 0);
      auto bit = [&](size_t row, size_t col) -> bool {
        return (masks[row * stride + col / 8] & (0x80 >> (col % 8))) != 0;
      };
      for (size_t row = 0; row < height; ++row) {
        for (size_t col = 0; col < width; ++col) {
          const bool andBit = bit(row, col);
          const bool xorBit = bit(row + height, col);
          const size_t out = (row * width + col) * 4;
          if (!andBit && !xorBit) {
            rgba[out] = rgba[out + 1] = rgba[out + 2] = 0;
            rgba[out + 3] = 255;
          } else if (!andBit && xorBit) {
            rgba[out] = rgba[out + 1] = rgba[out + 2] = 255;
            rgba[out + 3] = 255;
          } else if (andBit && xorBit) {
            // Render inverted pixels dark with a subtle white outline (added below) for contrast.
            rgba[out] = rgba[out + 1] = rgba[out + 2] = 24;
            rgba[out + 3] = 255;
            inverted[row * width + col] = 1;
          }
        }
      }
      // Add a 1px white outline around inverted pixels on transparent neighbors so I-beam is crisp
      // on both dark and light backgrounds.
      for (size_t row = 0; row < height; ++row) {
        for (size_t col = 0; col < width; ++col) {
          const size_t idx = row * width + col;
          if (rgba[idx * 4 + 3] != 0) continue;
          const bool touchesInverted =
              (row > 0 && inverted[(row - 1) * width + col]) ||
              (row + 1 < height && inverted[(row + 1) * width + col]) ||
              (col > 0 && inverted[row * width + (col - 1)]) ||
              (col + 1 < width && inverted[row * width + (col + 1)]);
          if (touchesInverted) {
            rgba[idx * 4] = rgba[idx * 4 + 1] = rgba[idx * 4 + 2] = 255;
            rgba[idx * 4 + 3] = 220;
          }
        }
      }
    }
  } else {
    width = height = hotX = hotY = 0;
    rgba.clear();
    ok = true;  // Unknown cursor format falls back to the Android pointer.
  }
  if (icon.hbmColor) DeleteObject(icon.hbmColor);
  if (icon.hbmMask) DeleteObject(icon.hbmMask);
  return ok;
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
  WSASetLastError(0);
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
  wsaStarted_ = true;
  SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (ls == INVALID_SOCKET) { WSACleanup(); wsaStarted_ = false; return false; }
  u_long nonblocking = 1;
  if (ioctlsocket(ls, FIONBIO, &nonblocking) == SOCKET_ERROR) {
    closesocket(ls);
    WSACleanup();
    wsaStarted_ = false;
    return false;
  }
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons((u_short)port_);
  if (inet_pton(AF_INET, bindAddress_.c_str(), &a.sin_addr) != 1) {
    closesocket(ls);
    WSACleanup();
    wsaStarted_ = false;
    return false;
  }
  if (bind(ls, (sockaddr*)&a, sizeof a) || listen(ls, 1)) {
    closesocket(ls);
    WSACleanup();
    wsaStarted_ = false;
    return false;
  }
  {
    std::lock_guard<std::mutex> l(socketMu_);
    listen_ = ls;
  }
  running_ = true;
  acceptThread_ = std::thread(&Server::acceptLoop, this);
  return true;
}

void Server::stop() {
  running_ = false;
  clientAlive_ = false;
  SOCKET ls = INVALID_SOCKET, client = INVALID_SOCKET;
  {
    std::lock_guard<std::mutex> l(socketMu_);
    if (listen_ != ~0ull) {
      ls = (SOCKET)listen_;
      listen_ = ~0ull;
    }
    if (activeClient_ != ~0ull) {
      client = (SOCKET)activeClient_;
      activeClient_ = ~0ull;
    }
  }
  if (ls != INVALID_SOCKET) { shutdown(ls, SD_BOTH); closesocket(ls); }
  if (client != INVALID_SOCKET) { shutdown(client, SD_BOTH); closesocket(client); }
  cv_.notify_all();
  if (acceptThread_.joinable()) acceptThread_.join();
  if (wsaStarted_) { WSACleanup(); wsaStarted_ = false; }
}

void Server::setAuthToken(const auth::Token& token, bool required) {
  std::lock_guard<std::mutex> l(authMu_);
  expectedToken_ = token;
  tokenRequired_ = required;
}

void Server::dropClient() {
  std::lock_guard<std::mutex> l(socketMu_);
  // shutdown only: the accept thread still owns the socket and closes it.
  if (activeClient_ != ~0ull) shutdown((SOCKET)activeClient_, SD_BOTH);
}

void Server::logLine(const std::string& message) const {
  if (onLog) {
    onLog(message);
  } else {
    std::printf("%s\n", message.c_str());
    std::fflush(stdout);
  }
}

void Server::sendRejectAndClose(uintptr_t sock, proto::RejectCode code,
                                const std::string& detail) {
  SOCKET c = (SOCKET)sock;
  std::vector<uint8_t> payload;
  payload.reserve(1 + detail.size());
  payload.push_back(static_cast<uint8_t>(code));
  payload.insert(payload.end(), detail.begin(), detail.end());
  auto frame = proto::makeFrame(proto::REJECT, 0, nowUs(), payload.data(),
                                static_cast<uint32_t>(payload.size()));
  sendAll(c, frame.data(), frame.size());
  shutdown(c, SD_SEND);
  closeClient(sock);
}

void Server::closeClient(uintptr_t sock) {
  SOCKET c = INVALID_SOCKET;
  {
    std::lock_guard<std::mutex> l(socketMu_);
    if (activeClient_ == sock) {
      c = (SOCKET)activeClient_;
      activeClient_ = ~0ull;
    }
  }
  if (c != INVALID_SOCKET) {
    shutdown(c, SD_BOTH);
    closesocket(c);
  }
}

static std::string formatPeerIp(const sockaddr_in& peer) {
  char ip[INET_ADDRSTRLEN]{};
  if (!inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip))) {
    return "unknown";
  }
  return std::string(ip);
}

static std::string formatPeer(const sockaddr_in& peer) {
  const std::string ip = formatPeerIp(peer);
  if (ip == "unknown") return ip;
  return ip + ":" + std::to_string(ntohs(peer.sin_port));
}

void Server::acceptLoop() {
  SOCKET ls;
  {
    std::lock_guard<std::mutex> l(socketMu_);
    ls = listen_ == ~0ull ? INVALID_SOCKET : (SOCKET)listen_;
  }
  if (ls == INVALID_SOCKET) return;
  while (running_) {
    sockaddr_in peer{};
    int peerLen = sizeof(peer);
    SOCKET c = accept(ls, reinterpret_cast<sockaddr*>(&peer), &peerLen);
    if (c == INVALID_SOCKET) { if (running_) Sleep(100); continue; }
    {
      std::lock_guard<std::mutex> l(socketMu_);
      if (!running_) { closesocket(c); break; }
      activeClient_ = c;
    }
    const std::string peerIp = formatPeerIp(peer);
    const std::string peerAddr = formatPeer(peer);
    logLine("[net] accepted TCP connection from " + peerAddr);

    u_long blocking = 0;
    if (ioctlsocket(c, FIONBIO, &blocking) == SOCKET_ERROR) {
      logLine("[net] closing " + peerAddr + ": failed to set blocking socket mode");
      closeClient(c);
      continue;
    }
    BOOL nd = TRUE;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char*)&nd, sizeof nd);
    int sndbuf = 256 * 1024;  // small kernel buffer so backpressure shows up quickly
    setsockopt(c, SOL_SOCKET, SO_SNDBUF, (const char*)&sndbuf, sizeof sndbuf);
    DWORD ioTimeout = 1500;
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (const char*)&ioTimeout, sizeof ioTimeout);

    // Validate HELLO and the configured codec before marking the client ready.
    uint8_t hb[proto::kHeaderSize];
    proto::Header h;
    DWORD to = 3000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
    if (!recvAll(c, hb, sizeof hb)) {
      const int err = WSAGetLastError();
      logLine("[net] closing " + peerAddr +
              ": did not receive 16-byte HELLO header (wsa=" + std::to_string(err) + ")");
      closeClient(c);
      continue;
    }
    std::memcpy(&h, hb, sizeof h);
    if (h.magic != proto::kMagic || h.type != proto::HELLO ||
        (h.length != 7 && h.length != 7 + auth::kTokenBytes)) {
      std::ostringstream oss;
      oss << "invalid HELLO header (magic=0x" << std::hex << static_cast<unsigned>(h.magic)
          << " type=0x" << static_cast<unsigned>(h.type) << std::dec << " len=" << h.length << ")";
      logLine("[net] rejected " + peerAddr + ": " + proto::rejectCodeName(proto::ERR_PROTOCOL_VERSION) +
              " - " + oss.str());
      sendRejectAndClose(c, proto::ERR_PROTOCOL_VERSION, oss.str());
      continue;
    }
    std::vector<uint8_t> hello(h.length);
    if (!recvAll(c, hello.data(), h.length)) {
      const int err = WSAGetLastError();
      logLine("[net] closing " + peerAddr +
              ": truncated HELLO payload (expected " + std::to_string(h.length) +
              "B, wsa=" + std::to_string(err) + ")");
      closeClient(c);
      continue;
    }
    uint16_t screenWidth, screenHeight, refreshHz;
    std::memcpy(&screenWidth, hello.data(), 2);
    std::memcpy(&screenHeight, hello.data() + 2, 2);
    std::memcpy(&refreshHz, hello.data() + 4, 2);
    const uint8_t codecMask = hello[6];
    const uint8_t* clientTokenPtr = (h.length > 7) ? (hello.data() + 7) : nullptr;
    const std::size_t clientTokenLen = (h.length > 7) ? (h.length - 7) : 0;
    {
      std::ostringstream oss;
      oss << "[net] HELLO from " << peerAddr << ": " << screenWidth << "x" << screenHeight
          << "@" << refreshHz << "Hz codec_mask=0x" << std::hex << static_cast<unsigned>(codecMask)
          << std::dec << " token=" << auth::maskRawToken(clientTokenPtr, clientTokenLen);
      logLine(oss.str());
    }
    if (!screenWidth || !screenHeight || !refreshHz || !codecMask || (codecMask & ~0x03)) {
      std::ostringstream oss;
      oss << "invalid HELLO parameters (" << screenWidth << "x" << screenHeight << "@" << refreshHz
          << "Hz codec_mask=0x" << std::hex << static_cast<unsigned>(codecMask) << ")";
      logLine("[net] rejected " + peerAddr + ": " + proto::rejectCodeName(proto::ERR_PROTOCOL_VERSION) +
              " - " + oss.str());
      sendRejectAndClose(c, proto::ERR_PROTOCOL_VERSION, oss.str());
      continue;
    }
    bool tokenValidForCrypto = false;
    auth::Token sessionAuthToken{};
    {
      std::lock_guard<std::mutex> l(authMu_);
      if (tokenRequired_) {
        const bool hasToken = (clientTokenLen == auth::kTokenBytes);
        const bool hasValidToken =
            hasToken &&
            auth::constantTimeEqual(clientTokenPtr, expectedToken_.data(), auth::kTokenBytes);
        const std::string expectedMasked = auth::maskToken(expectedToken_);
        const std::string clientMasked = auth::maskRawToken(clientTokenPtr, clientTokenLen);
        if (!hasValidToken) {
          const std::string detail =
              std::string(hasToken ? "wrong" : "missing") +
              " pairing token (relaunch via script or update token in Host settings)";
          logLine("[net] rejected " + peerAddr + ": " + proto::rejectCodeName(proto::ERR_BAD_TOKEN) +
                  " - " + (hasToken ? "token mismatch" : "token missing") +
                  " [client=" + clientMasked + ", expected=" + expectedMasked + "]");
          sendRejectAndClose(c, proto::ERR_BAD_TOKEN, detail);
          if (onBadToken) onBadToken(peerIp);
          continue;
        }
        tokenValidForCrypto = true;
        sessionAuthToken = expectedToken_;
        logLine("[net] auth OK for " + peerAddr + " [token=" + clientMasked + "]");
      } else {
        logLine("[net] auth skipped for " + peerAddr + " (token_required=false)");
      }
    }

    if (onClientDisplayInfo) {
      onClientDisplayInfo(static_cast<int>(screenWidth), static_cast<int>(screenHeight),
                          static_cast<int>(refreshHz));
    }

    auto waitForConfig = [&](int waitMs) {
      auto result = makeConfig ? makeConfig() : std::vector<uint8_t>{};
      if (result.empty() && makeConfig && waitMs > 0) {
        const auto readyDeadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
        while (running_ && result.empty() && std::chrono::steady_clock::now() < readyDeadline) {
          Sleep(50);
          result = makeConfig();
        }
      }
      return result;
    };

    auto cfg = waitForConfig(2500);
    if (cfg.empty()) {
      if (running_) {
        NotReadyInfo info;
        if (getNotReadyInfo) info = getNotReadyInfo();
        if (info.detail.empty()) {
          info.detail = "PC streamer not ready yet (waiting for virtual display/capture/encoder)";
        }
        logLine("[net] rejected " + peerAddr + ": " + proto::rejectCodeName(info.code) +
                " - " + info.detail);
        sendRejectAndClose(c, info.code, info.detail);
      } else {
        closeClient(c);
      }
      continue;
    }

    if (cfg[0] > 1 || !(codecMask & (1u << cfg[0]))) {
      const char* configuredName = (cfg[0] == 1) ? "hevc" : "h264";
      const bool wantHevc = (cfg[0] == 0);
      const char* fallbackName = wantHevc ? "hevc" : "h264";
      const bool altSupported = (codecMask & (1u << (wantHevc ? 1u : 0u))) != 0;
      bool recovered = false;
      if (altSupported && requestCodecFallback && requestCodecFallback(wantHevc)) {
        logLine("[net] codec mismatch for " + peerAddr + ": tablet does not advertise " +
                configuredName + "; falling back to " + fallbackName);
        const auto fallbackDeadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
        while (running_ && std::chrono::steady_clock::now() < fallbackDeadline) {
          Sleep(50);
          auto nextCfg = makeConfig ? makeConfig() : std::vector<uint8_t>{};
          if (!nextCfg.empty() && nextCfg[0] <= 1 && (codecMask & (1u << nextCfg[0]))) {
            cfg = std::move(nextCfg);
            recovered = true;
            break;
          }
        }
      }
      if (!recovered) {
        std::ostringstream oss;
        oss << "tablet codec_mask=0x" << std::hex << static_cast<unsigned>(codecMask)
            << " does not support PC codec " << configuredName;
        logLine("[net] rejected " + peerAddr + ": " +
                proto::rejectCodeName(proto::ERR_CODEC_MISMATCH) + " - " + oss.str());
        sendRejectAndClose(c, proto::ERR_CODEC_MISMATCH, oss.str());
        continue;
      }
    }

    {
      uint16_t cw = 0, ch = 0, cf = 0;
      if (cfg.size() >= 7) {
        std::memcpy(&cw, &cfg[1], 2);
        std::memcpy(&ch, &cfg[3], 2);
        std::memcpy(&cf, &cfg[5], 2);
      }
      logLine("[net] codec OK (" + std::string(cfg[0] == 1 ? "hevc" : "h264") + ") - sending CONFIG " +
              std::to_string(cw) + "x" + std::to_string(ch) + "@" + std::to_string(cf) + "fps to " +
              peerAddr);
    }

    // Enable AES-128-GCM transport encryption on non-loopback (LAN/Wi-Fi) connections
    // (or when explicitly forced for testing) if the client advertised crypto support.
    auth::AesGcm txCrypto, rxCrypto;
    const bool clientSupportsCrypto = (h.flags & proto::FLAG_HELLO_CRYPTO) != 0;
    const bool wantCrypto =
        tokenValidForCrypto && clientSupportsCrypto &&
        (peerIp != "127.0.0.1" || forceEncryption_.load(std::memory_order_acquire));
    if (wantCrypto) {
      uint8_t salt[auth::kCryptoSaltBytes]{};
      auth::Token sessionKey{};
      if (!auth::randomBytes(salt, sizeof(salt)) ||
          !auth::deriveSessionKey(sessionAuthToken, salt, sizeof(salt), sessionKey) ||
          !txCrypto.init(sessionKey) || !rxCrypto.init(sessionKey)) {
        logLine("[net] failed to initialize AES-128-GCM session for " + peerAddr);
        sendRejectAndClose(c, proto::ERR_PROTOCOL_VERSION, "failed to initialize LAN encryption");
        continue;
      }
      uint8_t cryptoPayload[1 + auth::kCryptoSaltBytes]{};
      cryptoPayload[0] = proto::CIPHER_AES_128_GCM;
      std::memcpy(cryptoPayload + 1, salt, sizeof(salt));
      auto cryptoFrame = proto::makeFrame(proto::CRYPTO_INIT, 0, nowUs(), cryptoPayload,
                                          static_cast<uint32_t>(sizeof(cryptoPayload)));
      if (!sendAll(c, cryptoFrame.data(), cryptoFrame.size())) {
        logLine("[net] closing " + peerAddr + ": failed to send CRYPTO_INIT");
        closeClient(c);
        continue;
      }
      logLine("[net] AES-128-GCM transport encryption enabled for " + peerAddr);
    }

    to = 0;  // blocking reads from here on
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);

    { std::lock_guard<std::mutex> l(mu_); q_.clear(); }
    clientAlive_ = true;
    ++clientGeneration_;
    stats_.connected = true;
    logLine("[net] client connected (" + peerAddr + ")");

    enqueue(proto::makeFrame(proto::CONFIG, 0, nowUs(), cfg.data(), (uint32_t)cfg.size()), false);
    if (onClientReady) onClientReady();

    const auth::AesGcm* txPtr = txCrypto.ready() ? &txCrypto : nullptr;
    const auth::AesGcm* rxPtr = rxCrypto.ready() ? &rxCrypto : nullptr;
    std::thread tx(&Server::senderLoop, this, (uintptr_t)c, txPtr);
    const std::string disconnectReason = readerLoop((uintptr_t)c, rxPtr);  // returns on disconnect

    clientAlive_ = false;
    cv_.notify_all();
    tx.join();
    if (onClientDisconnected) onClientDisconnected();
    closeClient(c);
    stats_.connected = false;
    logLine("[net] client disconnected (" + peerAddr + "): " + disconnectReason);
  }
}

void Server::dispatchClientFrame(const proto::Header& h, const std::vector<uint8_t>& payload) {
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
        if ((size_t)n * sizeof(proto::TouchEventV1) + 1 == payload.size()) {
          std::vector<proto::TouchEvent> ev(n);
          for (int i = 0; i < n; ++i) {
            proto::TouchEventV1 old{};
            std::memcpy(&old, payload.data() + 1 + i * sizeof(old), sizeof(old));
            ev[i] = {old.id, old.action, old.tool, old.buttons, old.x, old.y, old.pressure, 0.f, 0.f};
          }
          ev.erase(std::remove_if(ev.begin(), ev.end(), [](const auto& event) {
            return !validTouch(event);
          }), ev.end());
          if (!ev.empty()) touch_(ev.data(), (int)ev.size());
        }
      }
      break;
    case proto::TOUCH_EXT:
      if (touch_ && h.length >= 1) {
        int n = payload[0];
        if ((size_t)n * sizeof(proto::TouchEvent) + 1 == payload.size()) {
          std::vector<proto::TouchEvent> ev(n);
          std::memcpy(ev.data(), payload.data() + 1, n * sizeof(proto::TouchEvent));
          ev.erase(std::remove_if(ev.begin(), ev.end(), [](const auto& event) {
            return !validTouch(event);
          }), ev.end());
          if (!ev.empty()) touch_(ev.data(), (int)ev.size());
        }
      }
      break;
    case proto::SCROLL:
      if (h.length == 16 && scroll_) {
        float x, y, cursorX, cursorY;
        std::memcpy(&x, payload.data(), 4);
        std::memcpy(&y, payload.data() + 4, 4);
        std::memcpy(&cursorX, payload.data() + 8, 4);
        std::memcpy(&cursorY, payload.data() + 12, 4);
        if (std::isfinite(x) && std::isfinite(y) && std::isfinite(cursorX) && std::isfinite(cursorY) &&
            cursorX >= 0.f && cursorX <= 1.f && cursorY >= 0.f && cursorY <= 1.f)
          scroll_(std::clamp(x, -100.f, 100.f), std::clamp(y, -100.f, 100.f), cursorX, cursorY);
      }
      break;
    case proto::KEY:
      if (h.length == 4 && key_) {
        uint16_t code;
        std::memcpy(&code, payload.data() + 1, 2);
        if (payload[0] <= proto::UNICODE_KEY)
          key_(payload[0], code, payload[3] != 0);
      }
      break;
    default: break;
  }
}

std::string Server::readerLoop(uintptr_t sock, const auth::AesGcm* rxCrypto) {
  SOCKET s = (SOCKET)sock;
  uint64_t rxCounter = 0;
  for (;;) {
    uint8_t hb[proto::kHeaderSize];
    if (!recvAll(s, hb, sizeof hb)) {
      const int err = WSAGetLastError();
      return err == 0 ? "peer closed connection" : ("recv error wsa=" + std::to_string(err));
    }
    proto::Header h;
    std::memcpy(&h, hb, sizeof h);
    if (h.magic != proto::kMagic || h.length > (1u << 17)) {
      std::ostringstream oss;
      oss << "protocol desync (magic=0x" << std::hex << static_cast<unsigned>(h.magic)
          << std::dec << " len=" << h.length << ")";
      return oss.str();
    }
    std::vector<uint8_t> payload(h.length);
    if (h.length && !recvAll(s, payload.data(), h.length)) {
      const int err = WSAGetLastError();
      return err == 0 ? "peer closed mid-frame" : ("payload recv error wsa=" + std::to_string(err));
    }

    if (rxCrypto) {
      if (h.type != proto::ENC_FRAME) {
        return "received unencrypted frame on encrypted LAN session";
      }
      std::vector<uint8_t> plain;
      if (!rxCrypto->decrypt(1, rxCounter++, payload.data(), payload.size(), plain) ||
          plain.size() < proto::kHeaderSize) {
        return "AES-GCM decryption/authentication failed";
      }
      proto::Header inner{};
      std::memcpy(&inner, plain.data(), sizeof(inner));
      if (inner.magic != proto::kMagic ||
          inner.length != plain.size() - proto::kHeaderSize) {
        return "invalid decrypted inner frame";
      }
      std::vector<uint8_t> innerPayload(plain.begin() + proto::kHeaderSize, plain.end());
      dispatchClientFrame(inner, innerPayload);
    } else {
      dispatchClientFrame(h, payload);
    }
  }
}

void Server::senderLoop(uintptr_t sock, const auth::AesGcm* txCrypto) {
  SOCKET s = (SOCKET)sock;
  uint64_t lastPing = 0;
  uint64_t txCounter = 0;
  auto sendFrameBytes = [&](const std::vector<uint8_t>& frameBytes) -> bool {
    if (!txCrypto) {
      if (!sendAll(s, frameBytes.data(), frameBytes.size())) return false;
      stats_.bytesSent += frameBytes.size();
      return true;
    }
    std::vector<uint8_t> cipher;
    if (!txCrypto->encrypt(0, txCounter++, frameBytes.data(), frameBytes.size(), cipher)) {
      return false;
    }
    auto env = proto::makeFrame(proto::ENC_FRAME, 0, nowUs(), cipher.data(),
                                static_cast<uint32_t>(cipher.size()));
    if (!sendAll(s, env.data(), env.size())) return false;
    stats_.bytesSent += env.size();
    return true;
  };
  while (clientAlive_) {
    Item it;
    {
      std::unique_lock<std::mutex> l(mu_);
      cv_.wait_for(l, std::chrono::milliseconds(500), [&] { return !q_.empty() || !clientAlive_; });
      if (!clientAlive_) break;
      if (!q_.empty()) { it = std::move(q_.front()); q_.pop_front(); }
    }
    if (!it.bytes.empty()) {
      if (!sendFrameBytes(it.bytes)) { shutdown(s, SD_BOTH); break; }
    }
    uint64_t t = nowUs();
    if (t - lastPing > 1'000'000) {
      lastPing = t;
      auto p = proto::makeFrame(proto::PING, 0, t, (const uint8_t*)&t, 8);
      if (!sendFrameBytes(p)) { shutdown(s, SD_BOTH); break; }
    }
  }
}

void Server::enqueue(std::vector<uint8_t>&& frame, bool droppable) {
  std::lock_guard<std::mutex> l(mu_);
  q_.push_back({std::move(frame), droppable ? QueueKind::Video : QueueKind::Control});
  cv_.notify_one();
}

void Server::enqueueCursor(std::vector<uint8_t>&& frame) {
  std::lock_guard<std::mutex> l(mu_);
  for (auto it = q_.begin(); it != q_.end();) {
    proto::Header h{};
    if (it->bytes.size() >= sizeof(h)) std::memcpy(&h, it->bytes.data(), sizeof(h));
    // A queued shape must survive position-only updates, or the tablet keeps the old pointer.
    proto::Header next{};
    std::memcpy(&next, frame.data(), sizeof(next));
    const bool superseded = h.type == proto::CURSOR &&
        (!(h.flags & proto::CURSOR_SHAPE) || (next.flags & proto::CURSOR_SHAPE));
    if (it->bytes.size() >= sizeof(h) && superseded) it = q_.erase(it);
    else ++it;
  }
  q_.push_back({std::move(frame), QueueKind::Control});
  cv_.notify_one();
}

void Server::sendCursor(int monitorX, int monitorY, int width, int height) {
  if (!clientAlive_ || width <= 0 || height <= 0) return;
  const uint64_t generation = clientGeneration_.load();
  if (generation != cursorPrevGeneration_) {
    cursorLastX_ = cursorLastY_ = -1;
    cursorLastVisible_ = false;
    cursorPrevGeneration_ = generation;
  }
  CURSORINFO ci{sizeof(ci)};
  if (!GetCursorInfo(&ci)) return;
  bool visible = (ci.flags & CURSOR_SHOWING) != 0 &&
      ci.ptScreenPos.x >= monitorX && ci.ptScreenPos.y >= monitorY &&
      ci.ptScreenPos.x < monitorX + width && ci.ptScreenPos.y < monitorY + height;
  float x = std::clamp((ci.ptScreenPos.x - monitorX) / (float)std::max(1, width - 1), 0.f, 1.f);
  float y = std::clamp((ci.ptScreenPos.y - monitorY) / (float)std::max(1, height - 1), 0.f, 1.f);
  bool shapeChanged = static_cast<void*>(ci.hCursor) != cachedCursor_;
  bool sendShape = shapeChanged || cursorLastX_ == -1;
  if (shapeChanged) {
    cachedCursor_ = static_cast<void*>(ci.hCursor);
    if (!readCursorShape(ci.hCursor, cursorShapeWidth_, cursorShapeHeight_,
                         cursorHotX_, cursorHotY_, cursorShape_)) {
      cursorShapeWidth_ = cursorShapeHeight_ = cursorHotX_ = cursorHotY_ = 0;
      cursorShape_.clear();
    }
  }
  int px = (int)(x * 65535), py = (int)(y * 65535);
  if (!sendShape && visible == cursorLastVisible_ && px == cursorLastX_ && py == cursorLastY_) return;
  cursorLastVisible_ = visible;
  cursorLastX_ = px;
  cursorLastY_ = py;

  std::vector<uint8_t> payload(17 + (sendShape ? cursorShape_.size() : 0));
  std::memcpy(payload.data(), &x, 4);
  std::memcpy(payload.data() + 4, &y, 4);
  payload[8] = visible ? 1 : 0;
  std::memcpy(payload.data() + 9, &cursorShapeWidth_, 2);
  std::memcpy(payload.data() + 11, &cursorShapeHeight_, 2);
  std::memcpy(payload.data() + 13, &cursorHotX_, 2);
  std::memcpy(payload.data() + 15, &cursorHotY_, 2);
  if (sendShape && !cursorShape_.empty())
    std::memcpy(payload.data() + 17, cursorShape_.data(), cursorShape_.size());
  enqueueCursor(proto::makeFrame(proto::CURSOR, sendShape ? proto::CURSOR_SHAPE : 0,
                                 nowUs(), payload.data(), (uint32_t)payload.size()));
}

void Server::sendAudio(uint32_t sampleRate, uint8_t channels, const int16_t* samples,
                       size_t sampleCount, uint64_t ptsUs) {
  if (!clientAlive_ || !samples || sampleCount == 0 || (channels != 1 && channels != 2)) return;
  const size_t pcmBytes = sampleCount * sizeof(int16_t);
  std::vector<uint8_t> payload(6 + pcmBytes);
  std::memcpy(payload.data(), &sampleRate, 4);
  payload[4] = channels;
  payload[5] = 16;
  std::memcpy(payload.data() + 6, samples, pcmBytes);
  auto f = proto::makeFrame(proto::AUDIO, 0, ptsUs, payload.data(),
                            static_cast<uint32_t>(payload.size()));
  std::lock_guard<std::mutex> l(mu_);
  size_t queuedAudio = 0;
  for (const auto& item : q_) {
    if (item.kind == QueueKind::Audio) ++queuedAudio;
  }
  while (queuedAudio >= 6) {
    auto it = std::find_if(q_.begin(), q_.end(), [](const Item& item) {
      return item.kind == QueueKind::Audio;
    });
    if (it == q_.end()) break;
    q_.erase(it);
    --queuedAudio;
  }
  q_.push_back({std::move(f), QueueKind::Audio});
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
    for (auto& i : q_) videos += (i.kind == QueueKind::Video);
    if (!key && videos >= 2) {
      for (auto it = q_.begin(); it != q_.end();) {
        if (it->kind == QueueKind::Video) { it = q_.erase(it); stats_.framesDropped++; } else ++it;
      }
      stats_.framesDropped++;  // the frame we were about to enqueue
      needIdr = true;
    } else {
      if (key) {  // a keyframe supersedes anything queued before it
        for (auto it = q_.begin(); it != q_.end();) {
          if (it->kind == QueueKind::Video) { it = q_.erase(it); stats_.framesDropped++; } else ++it;
        }
      }
      q_.push_back({std::move(f), QueueKind::Video});
      stats_.framesSent++;
      cv_.notify_one();
    }
  }
  if (needIdr && onIdrRequest) onIdrRequest();
}
