#include "auth.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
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

bool randomBytes(uint8_t* out, std::size_t length) {
  if (!out || length == 0) return false;
  return BCryptGenRandom(nullptr, out, static_cast<ULONG>(length),
                         BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

bool deriveSessionKey(const Token& token, const uint8_t* salt, std::size_t saltLen, Token& outKey) {
  if (!salt || saltLen == 0) return false;
  BCRYPT_ALG_HANDLE hAlg = nullptr;
  BCRYPT_HASH_HANDLE hHash = nullptr;
  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
  bool ok = false;
  if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
    uint8_t digest[32]{};
    if (BCryptHashData(hHash, const_cast<PUCHAR>(token.data()),
                       static_cast<ULONG>(token.size()), 0) == 0 &&
        BCryptHashData(hHash, const_cast<PUCHAR>(salt), static_cast<ULONG>(saltLen), 0) == 0 &&
        BCryptFinishHash(hHash, digest, sizeof(digest), 0) == 0) {
      std::memcpy(outKey.data(), digest, outKey.size());
      ok = true;
    }
    BCryptDestroyHash(hHash);
  }
  BCryptCloseAlgorithmProvider(hAlg, 0);
  return ok;
}

static void buildNonce(uint8_t direction, uint64_t counter, uint8_t nonce[kGcmNonceBytes]) {
  nonce[0] = direction;
  nonce[1] = 0;
  nonce[2] = 0;
  nonce[3] = 0;
  std::memcpy(nonce + 4, &counter, 8);
}

AesGcm::~AesGcm() { reset(); }

void AesGcm::reset() {
  if (keyHandle_) {
    BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(keyHandle_));
    keyHandle_ = nullptr;
  }
  if (algHandle_) {
    BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(algHandle_), 0);
    algHandle_ = nullptr;
  }
}

bool AesGcm::init(const Token& key) {
  reset();
  BCRYPT_ALG_HANDLE hAlg = nullptr;
  if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
  if (BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
                        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                        static_cast<ULONG>(sizeof(BCRYPT_CHAIN_MODE_GCM)), 0) != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return false;
  }
  BCRYPT_KEY_HANDLE hKey = nullptr;
  if (BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0,
                                 const_cast<PUCHAR>(key.data()),
                                 static_cast<ULONG>(key.size()), 0) != 0) {
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return false;
  }
  algHandle_ = hAlg;
  keyHandle_ = hKey;
  return true;
}

bool AesGcm::encrypt(uint8_t direction, uint64_t counter, const uint8_t* plain, std::size_t len,
                     std::vector<uint8_t>& outCipherAndTag) const {
  if (!keyHandle_ || (!plain && len > 0)) return false;
  uint8_t nonce[kGcmNonceBytes]{};
  buildNonce(direction, counter, nonce);
  outCipherAndTag.resize(len + kGcmTagBytes);

  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
  BCRYPT_INIT_AUTH_MODE_INFO(info);
  info.pbNonce = nonce;
  info.cbNonce = sizeof(nonce);
  info.pbTag = outCipherAndTag.data() + len;
  info.cbTag = static_cast<ULONG>(kGcmTagBytes);

  ULONG cbResult = 0;
  const NTSTATUS status = BCryptEncrypt(
      static_cast<BCRYPT_KEY_HANDLE>(keyHandle_),
      const_cast<PUCHAR>(plain), static_cast<ULONG>(len),
      &info, nullptr, 0,
      outCipherAndTag.data(), static_cast<ULONG>(len),
      &cbResult, 0);
  return status == 0 && cbResult == len;
}

bool AesGcm::decrypt(uint8_t direction, uint64_t counter, const uint8_t* cipherAndTag,
                     std::size_t len, std::vector<uint8_t>& outPlain) const {
  if (!keyHandle_ || !cipherAndTag || len < kGcmTagBytes) return false;
  const std::size_t cipherLen = len - kGcmTagBytes;
  uint8_t nonce[kGcmNonceBytes]{};
  buildNonce(direction, counter, nonce);
  outPlain.resize(cipherLen);

  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
  BCRYPT_INIT_AUTH_MODE_INFO(info);
  info.pbNonce = nonce;
  info.cbNonce = sizeof(nonce);
  info.pbTag = const_cast<PUCHAR>(cipherAndTag + cipherLen);
  info.cbTag = static_cast<ULONG>(kGcmTagBytes);

  ULONG cbResult = 0;
  const NTSTATUS status = BCryptDecrypt(
      static_cast<BCRYPT_KEY_HANDLE>(keyHandle_),
      const_cast<PUCHAR>(cipherAndTag), static_cast<ULONG>(cipherLen),
      &info, nullptr, 0,
      outPlain.data(), static_cast<ULONG>(cipherLen),
      &cbResult, 0);
  return status == 0 && cbResult == cipherLen;
}

}  // namespace auth
