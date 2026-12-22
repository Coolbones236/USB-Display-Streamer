#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace auth {

constexpr std::size_t kTokenBytes = 16;
constexpr std::size_t kTokenHexLength = kTokenBytes * 2;
constexpr std::size_t kCryptoSaltBytes = 12;
constexpr std::size_t kGcmNonceBytes = 12;
constexpr std::size_t kGcmTagBytes = 16;
using Token = std::array<uint8_t, kTokenBytes>;

// Returns %LOCALAPPDATA%\usb-display\token (or empty if unavailable).
std::string defaultTokenPath();

// Parses a 32-character hexadecimal token string (ignoring surrounding whitespace).
bool parseHexToken(const std::string& text, Token& out);

// Formats a 16-byte token as 32 lowercase hexadecimal characters.
std::string formatHexToken(const Token& token);

// Returns a masked representation suitable for logs (first 4 hex chars + byte/hex length).
std::string maskToken(const Token& token);
std::string maskRawToken(const uint8_t* data, std::size_t length);

// Loads the pairing token from `path`, or generates and persists a new random token if missing.
bool loadOrCreateToken(const std::string& path, Token& out, std::string& hexOut,
                       std::string& error);

// Constant-time byte comparison to avoid timing side channels.
bool constantTimeEqual(const uint8_t* a, const uint8_t* b, std::size_t length);

// Fills `out` with cryptographically secure random bytes.
bool randomBytes(uint8_t* out, std::size_t length);

// Derives a 16-byte AES-128-GCM session key = SHA256(token || salt)[0..15].
bool deriveSessionKey(const Token& token, const uint8_t* salt, std::size_t saltLen, Token& outKey);

// Windows CNG AES-128-GCM helper (use separate instances for TX and RX threads).
class AesGcm {
 public:
  AesGcm() = default;
  ~AesGcm();
  AesGcm(const AesGcm&) = delete;
  AesGcm& operator=(const AesGcm&) = delete;

  bool init(const Token& key);
  void reset();
  bool ready() const { return keyHandle_ != nullptr; }

  // Encrypts `plain` into `ciphertext || tag[16]`.
  bool encrypt(uint8_t direction, uint64_t counter, const uint8_t* plain, std::size_t len,
               std::vector<uint8_t>& outCipherAndTag) const;

  // Decrypts and authenticates `ciphertext || tag[16]` into `outPlain`.
  bool decrypt(uint8_t direction, uint64_t counter, const uint8_t* cipherAndTag, std::size_t len,
               std::vector<uint8_t>& outPlain) const;

 private:
  void* algHandle_ = nullptr;
  void* keyHandle_ = nullptr;
};

}  // namespace auth
