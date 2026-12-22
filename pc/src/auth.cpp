#include "auth.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace auth {
namespace {

std::string trim(std::string value) {
  auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
  value.erase(value.begin(), std::find_if_not(value.begin(), value.end(), isSpace));
  value.erase(std::find_if_not(value.rbegin(), value.rend(), isSpace).base(), value.end());
  return value;
}

int hexNibble(char ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
  return -1;
}

bool generateRandomToken(Token& out, std::string& error) {
  const NTSTATUS status = BCryptGenRandom(nullptr, out.data(),
                                          static_cast<ULONG>(out.size()),
                                          BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  if (status != 0) {
    error = "BCryptGenRandom failed";
    return false;
  }
  return true;
}

}  // namespace

std::string defaultTokenPath() {
  char buf[MAX_PATH * 4]{};
  const DWORD len = GetEnvironmentVariableA("LOCALAPPDATA", buf, sizeof(buf));
  if (len == 0 || len >= sizeof(buf)) return {};
  return (std::filesystem::path(std::string(buf, len)) / "usb-display" / "token").string();
}

bool parseHexToken(const std::string& text, Token& out) {
  std::string input = text;
  if (input.size() >= 3 &&
      static_cast<unsigned char>(input[0]) == 0xEF &&
      static_cast<unsigned char>(input[1]) == 0xBB &&
      static_cast<unsigned char>(input[2]) == 0xBF) {
    input.erase(0, 3);
  }
  const std::string cleaned = trim(std::move(input));
  if (cleaned.size() != kTokenHexLength) return false;
  Token parsed{};
  for (std::size_t i = 0; i < kTokenBytes; ++i) {
    const int hi = hexNibble(cleaned[i * 2]);
    const int lo = hexNibble(cleaned[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    parsed[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  out = parsed;
  return true;
}

std::string formatHexToken(const Token& token) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string result;
  result.reserve(kTokenHexLength);
  for (uint8_t b : token) {
    result.push_back(kHex[(b >> 4) & 0x0F]);
    result.push_back(kHex[b & 0x0F]);
  }
  return result;
}

std::string maskRawToken(const uint8_t* data, std::size_t length) {
  if (!data || length == 0) return "<missing (0 bytes)>";
  static constexpr char kHex[] = "0123456789abcdef";
  std::string prefix;
  const std::size_t prefixBytes = std::min<std::size_t>(length, 2);
  prefix.reserve(prefixBytes * 2);
  for (std::size_t i = 0; i < prefixBytes; ++i) {
    prefix.push_back(kHex[(data[i] >> 4) & 0x0F]);
    prefix.push_back(kHex[data[i] & 0x0F]);
  }
  return prefix + "... (" + std::to_string(length) + "B/" +
         std::to_string(length * 2) + "hex)";
}

std::string maskToken(const Token& token) {
  return maskRawToken(token.data(), token.size());
}

bool loadOrCreateToken(const std::string& path, Token& out, std::string& hexOut,
                       std::string& error) {
  if (path.empty()) {
    error = "pairing token path is empty";
    return false;
  }

  std::error_code ec;
  const std::filesystem::path tokenPath(path);
  if (std::filesystem::exists(tokenPath, ec) && !ec) {
    std::ifstream in(tokenPath);
    if (!in) {
      error = "cannot open pairing token file '" + path + "'";
      return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    if (parseHexToken(ss.str(), out)) {
      hexOut = formatHexToken(out);
      error.clear();
      return true;
    }
    // Corrupt or truncated token file -> regenerate cleanly.
  }

  if (!generateRandomToken(out, error)) return false;
  hexOut = formatHexToken(out);

  if (tokenPath.has_parent_path()) {
    std::filesystem::create_directories(tokenPath.parent_path(), ec);
    if (ec) {
      error = "cannot create pairing token directory: " + ec.message();
      return false;
    }
  }

  std::ofstream file(tokenPath, std::ios::out | std::ios::trunc | std::ios::binary);
  if (!file) {
    error = "cannot write pairing token file '" + path + "'";
    return false;
  }
  file << hexOut << '\n';
  file.flush();
  if (!file) {
    error = "error writing pairing token file '" + path + "'";
    return false;
  }
  error.clear();
  return true;
}

bool constantTimeEqual(const uint8_t* a, const uint8_t* b, std::size_t length) {
  if (!a || !b) return false;
  volatile uint8_t diff = 0;
  for (std::size_t i = 0; i < length; ++i) {
    diff = static_cast<uint8_t>(diff | (a[i] ^ b[i]));
  }
  return diff == 0;
}

}  // namespace auth
