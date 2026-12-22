#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace auth {

constexpr std::size_t kTokenBytes = 16;
constexpr std::size_t kTokenHexLength = kTokenBytes * 2;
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

}  // namespace auth
