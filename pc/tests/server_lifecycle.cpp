#include "auth.h"
#include "server.h"
#include <winsock2.h>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

static int availablePort() {
  SOCKET probe = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (probe == INVALID_SOCKET) return 0;
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  int port = 0;
  if (bind(probe, (sockaddr*)&address, sizeof address) == 0) {
    int size = sizeof address;
    if (getsockname(probe, (sockaddr*)&address, &size) == 0) port = ntohs(address.sin_port);
  }
  closesocket(probe);
  return port;
}

static SOCKET connectLoopback(int port) {
  SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (client == INVALID_SOCKET) return INVALID_SOCKET;
  sockaddr_in target{};
  target.sin_family = AF_INET;
  target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  target.sin_port = htons((u_short)port);
  if (connect(client, (sockaddr*)&target, sizeof target)) {
    closesocket(client);
    return INVALID_SOCKET;
  }
  DWORD receiveTimeout = 250;
  setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&receiveTimeout, sizeof receiveTimeout);
  return client;
}

static bool sendFrame(SOCKET client, const std::vector<uint8_t>& frame) {
  size_t sent = 0;
  while (sent < frame.size()) {
    int n = send(client, (const char*)frame.data() + sent, (int)(frame.size() - sent), 0);
    if (n <= 0) return false;
    sent += (size_t)n;
  }
  return true;
}

static bool waitForRejectAndClose(SOCKET client, proto::RejectCode expectedCode) {
  std::vector<uint8_t> received;
  char bytes[256];
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  bool closed = false;
  while (std::chrono::steady_clock::now() < deadline) {
    const int result = recv(client, bytes, sizeof bytes, 0);
    if (result > 0) {
      received.insert(received.end(), reinterpret_cast<uint8_t*>(bytes),
                      reinterpret_cast<uint8_t*>(bytes) + result);
      continue;
    }
    if (result == 0 || (result == SOCKET_ERROR && WSAGetLastError() != WSAETIMEDOUT)) {
      closed = true;
      break;
    }
  }
  if (!closed || received.size() < proto::kHeaderSize + 1) return false;
  proto::Header h{};
  std::memcpy(&h, received.data(), sizeof h);
  if (h.magic != proto::kMagic || h.type != proto::REJECT || h.length < 1 ||
      received.size() < proto::kHeaderSize + h.length) {
    return false;
  }
  return received[proto::kHeaderSize] == static_cast<uint8_t>(expectedCode);
}

static bool waitForClose(SOCKET client) {
  char bytes[256];
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    const int result = recv(client, bytes, sizeof bytes, 0);
    if (result == 0 || (result == SOCKET_ERROR && WSAGetLastError() != WSAETIMEDOUT)) {
      return true;
    }
  }
  return false;
}

int main() {
  // 1. Verify pairing token creation, persistence, and hex parsing.
  const auto tokenPath = std::filesystem::temp_directory_path() /
      ("usb-display-token-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  auth::Token created{}, reloaded{};
  std::string hex1, hex2, authError;
  if (!auth::loadOrCreateToken(tokenPath.string(), created, hex1, authError) ||
      hex1.size() != auth::kTokenHexLength) {
    std::filesystem::remove(tokenPath);
    return 10;
  }
  if (!auth::loadOrCreateToken(tokenPath.string(), reloaded, hex2, authError) ||
      hex1 != hex2 || !auth::constantTimeEqual(created.data(), reloaded.data(), auth::kTokenBytes)) {
    std::filesystem::remove(tokenPath);
    return 11;
  }
  // Verify UTF-8 BOM-prefixed token files are accepted without regenerating a new token.
  {
    std::ofstream bomFile(tokenPath, std::ios::out | std::ios::trunc | std::ios::binary);
    bomFile << "\xEF\xBB\xBF" << hex1 << "\r\n";
  }
  auth::Token fromBom{};
  std::string hexBom;
  if (!auth::loadOrCreateToken(tokenPath.string(), fromBom, hexBom, authError) ||
      hexBom != hex1 || !auth::constantTimeEqual(created.data(), fromBom.data(), auth::kTokenBytes)) {
    std::filesystem::remove(tokenPath);
    return 16;
  }
  std::filesystem::remove(tokenPath);

  // 1b. Verify AES-128-GCM key derivation, encrypt/decrypt round-trip, and tamper detection.
  {
    const uint8_t salt[auth::kCryptoSaltBytes] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    auth::Token key{};
    if (!auth::deriveSessionKey(created, salt, sizeof(salt), key)) return 19;
    auth::AesGcm gcm;
    if (!gcm.init(key)) return 20;
    const std::vector<uint8_t> plain = proto::makeFrame(proto::PING, 0, 1234, salt, 8);
    std::vector<uint8_t> cipher, decrypted;
    if (!gcm.encrypt(0, 7, plain.data(), plain.size(), cipher) ||
        cipher.size() != plain.size() + auth::kGcmTagBytes ||
        !gcm.decrypt(0, 7, cipher.data(), cipher.size(), decrypted) ||
        decrypted != plain) {
      return 21;
    }
    cipher[0] ^= 0xFF;
    if (gcm.decrypt(0, 7, cipher.data(), cipher.size(), decrypted)) {
      return 22;  // tampered ciphertext must fail authentication
    }
  }

  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa)) return 1;
  const int port = availablePort();
  if (!port) { WSACleanup(); return 2; }

  Stats stats;
  Server server(port, stats);
  server.setAuthToken(created, true);
  std::atomic<bool> ready{false};
  std::atomic<bool> streamReady{false};
  server.makeConfig = [&] {
    return streamReady.load() ? std::vector<uint8_t>(13, 0) : std::vector<uint8_t>{};
  };
  server.onClientReady = [&] { ready = true; };
  if (!server.start()) { WSACleanup(); return 3; }

  // 2. Client without pairing token must receive REJECT(ERR_BAD_TOKEN) and close.
  {
    SOCKET unauth = connectLoopback(port);
    if (unauth == INVALID_SOCKET) { server.stop(); WSACleanup(); return 12; }
    const uint8_t hello[] = {0x80, 0x07, 0x38, 0x04, 60, 0, 1};
    sendFrame(unauth, proto::makeFrame(proto::HELLO, 0, 0, hello, sizeof hello));
    const bool rejected = waitForRejectAndClose(unauth, proto::ERR_BAD_TOKEN);
    closesocket(unauth);
    if (!rejected || ready.load()) { server.stop(); WSACleanup(); return 13; }
  }

  // 3. Client with wrong pairing token must receive REJECT(ERR_BAD_TOKEN) and close.
  {
    SOCKET wrong = connectLoopback(port);
    if (wrong == INVALID_SOCKET) { server.stop(); WSACleanup(); return 14; }
    std::vector<uint8_t> hello = {0x80, 0x07, 0x38, 0x04, 60, 0, 1};
    for (uint8_t b : created) hello.push_back(static_cast<uint8_t>(b ^ 0xFF));
    sendFrame(wrong, proto::makeFrame(proto::HELLO, 0, 0, hello.data(), (uint32_t)hello.size()));
    const bool rejected = waitForRejectAndClose(wrong, proto::ERR_BAD_TOKEN);
    closesocket(wrong);
    if (!rejected || ready.load()) { server.stop(); WSACleanup(); return 15; }
  }

  // 3b. Client with valid token but incompatible codec must receive REJECT(ERR_CODEC_MISMATCH).
  {
    streamReady = true;
    SOCKET badCodec = connectLoopback(port);
    if (badCodec == INVALID_SOCKET) { server.stop(); WSACleanup(); return 17; }
    // Server's makeConfig returns codec=0 (H.264), client advertises only bit1 (HEVC=0x02).
    std::vector<uint8_t> hello = {0x80, 0x07, 0x38, 0x04, 60, 0, 0x02};
    hello.insert(hello.end(), created.begin(), created.end());
    sendFrame(badCodec, proto::makeFrame(proto::HELLO, 0, 0, hello.data(), (uint32_t)hello.size()));
    const bool rejected = waitForRejectAndClose(badCodec, proto::ERR_CODEC_MISMATCH);
    closesocket(badCodec);
    streamReady = false;
    if (!rejected || ready.load()) { server.stop(); WSACleanup(); return 18; }
  }

  // 4. Client with valid pairing token waits briefly for stream readiness, connects with
  //    forced AES-128-GCM encryption, verifies CRYPTO_INIT + encrypted CONFIG, and closes cleanly.
  server.setForceEncryption(true);
  std::thread markReady([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    streamReady = true;
  });
  SOCKET client = connectLoopback(port);
  if (client == INVALID_SOCKET) { markReady.join(); server.stop(); WSACleanup(); return 4; }
  std::vector<uint8_t> hello = {0x80, 0x07, 0x38, 0x04, 60, 0, 1};
  hello.insert(hello.end(), created.begin(), created.end());
  sendFrame(client, proto::makeFrame(proto::HELLO, proto::FLAG_HELLO_CRYPTO, 0,
                                     hello.data(), (uint32_t)hello.size()));

  const auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!ready && std::chrono::steady_clock::now() < readyDeadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  markReady.join();
  if (!ready) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 5;
  }

  // Read CRYPTO_INIT + first encrypted ENC_FRAME (CONFIG) and decrypt it.
  auto recvExact = [](SOCKET s, uint8_t* dst, size_t n) -> bool {
    size_t got = 0;
    const auto dl = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (got < n && std::chrono::steady_clock::now() < dl) {
      int r = recv(s, reinterpret_cast<char*>(dst + got), static_cast<int>(n - got), 0);
      if (r > 0) got += static_cast<size_t>(r);
      else if (r == 0 || WSAGetLastError() != WSAETIMEDOUT) return false;
    }
    return got == n;
  };
  proto::Header ch{};
  uint8_t cpay[1 + auth::kCryptoSaltBytes]{};
  if (!recvExact(client, reinterpret_cast<uint8_t*>(&ch), sizeof(ch)) ||
      ch.magic != proto::kMagic || ch.type != proto::CRYPTO_INIT ||
      ch.length != sizeof(cpay) || !recvExact(client, cpay, sizeof(cpay)) ||
      cpay[0] != proto::CIPHER_AES_128_GCM) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 23;
  }
  auth::Token sessionKey{};
  auth::AesGcm clientGcm;
  if (!auth::deriveSessionKey(created, cpay + 1, auth::kCryptoSaltBytes, sessionKey) ||
      !clientGcm.init(sessionKey)) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 24;
  }
  proto::Header eh{};
  if (!recvExact(client, reinterpret_cast<uint8_t*>(&eh), sizeof(eh)) ||
      eh.magic != proto::kMagic || eh.type != proto::ENC_FRAME || eh.length <= auth::kGcmTagBytes) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 25;
  }
  std::vector<uint8_t> encBuf(eh.length), decBuf;
  if (!recvExact(client, encBuf.data(), encBuf.size()) ||
      !clientGcm.decrypt(0, 0, encBuf.data(), encBuf.size(), decBuf) ||
      decBuf.size() < proto::kHeaderSize) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 26;
  }
  proto::Header innerCfg{};
  std::memcpy(&innerCfg, decBuf.data(), sizeof(innerCfg));
  if (innerCfg.magic != proto::kMagic || innerCfg.type != proto::CONFIG || innerCfg.length != 13) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 27;
  }

  const auto start = std::chrono::steady_clock::now();
  server.stop();
  const auto elapsed = std::chrono::steady_clock::now() - start;
  const bool closed = waitForClose(client);
  closesocket(client);
  WSACleanup();
  return elapsed < std::chrono::seconds(2) && closed ? 0 : 6;
}
