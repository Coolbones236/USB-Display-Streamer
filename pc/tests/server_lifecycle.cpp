#include "server.h"
#include <winsock2.h>
#include <chrono>
#include <cstring>
#include <thread>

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

int main() {
  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa)) return 1;
  const int port = availablePort();
  if (!port) { WSACleanup(); return 2; }

  Stats stats;
  Server server(port, stats);
  std::atomic<bool> ready{false};
  server.makeConfig = [] { return std::vector<uint8_t>(13, 0); };
  server.onClientReady = [&] { ready = true; };
  if (!server.start()) { WSACleanup(); return 3; }

  SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in target{};
  target.sin_family = AF_INET;
  target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  target.sin_port = htons((u_short)port);
  if (client == INVALID_SOCKET || connect(client, (sockaddr*)&target, sizeof target)) {
    if (client != INVALID_SOCKET) closesocket(client);
    server.stop();
    WSACleanup();
    return 4;
  }
  DWORD receiveTimeout = 250;
  setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char*)&receiveTimeout, sizeof receiveTimeout);

  const uint8_t hello[] = {0x80, 0x07, 0x38, 0x04, 60, 0, 1};
  auto frame = proto::makeFrame(proto::HELLO, 0, 0, hello, sizeof hello);
  size_t sent = 0;
  while (sent < frame.size()) {
    int n = send(client, (const char*)frame.data() + sent, (int)(frame.size() - sent), 0);
    if (n <= 0) break;
    sent += (size_t)n;
  }
  const auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!ready && std::chrono::steady_clock::now() < readyDeadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  if (!ready) {
    closesocket(client);
    server.stop();
    WSACleanup();
    return 5;
  }

  const auto start = std::chrono::steady_clock::now();
  server.stop();
  const auto elapsed = std::chrono::steady_clock::now() - start;
  char bytes[1024];
  bool closed = false;
  const auto closeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < closeDeadline) {
    const int result = recv(client, bytes, sizeof bytes, 0);
    if (result == 0 || (result == SOCKET_ERROR && WSAGetLastError() != WSAETIMEDOUT)) {
      closed = true;
      break;
    }
  }
  closesocket(client);
  WSACleanup();
  return elapsed < std::chrono::seconds(2) && closed ? 0 : 6;
}
