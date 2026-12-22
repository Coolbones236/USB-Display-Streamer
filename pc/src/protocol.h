#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

// Keep in sync with docs/protocol.md and android Protocol.kt.
namespace proto {

constexpr uint16_t kMagic = 0x5544;
constexpr size_t kHeaderSize = 16;

enum Type : uint8_t {
  HELLO = 0x01, CONFIG = 0x02, VIDEO = 0x03,
  PING = 0x04, PONG = 0x05, REQ_IDR = 0x06, REJECT = 0x07,
  ENC_FRAME = 0x08, CRYPTO_INIT = 0x09,
  TOUCH = 0x10, SCROLL = 0x11, KEY = 0x12, TOUCH_EXT = 0x14,
  CURSOR = 0x20, AUDIO = 0x21,
};

enum HelloFlags : uint8_t { FLAG_HELLO_CRYPTO = 1 };
enum CryptoCipher : uint8_t { CIPHER_AES_128_GCM = 1 };

enum RejectCode : uint8_t {
  ERR_BAD_TOKEN = 1,
  ERR_CODEC_MISMATCH = 2,
  ERR_PROTOCOL_VERSION = 3,
  ERR_DISPLAY_INIT = 4,
  ERR_SERVER_STOPPED = 5,
};

inline const char* rejectCodeName(RejectCode code) {
  switch (code) {
    case ERR_BAD_TOKEN: return "ERR_BAD_TOKEN";
    case ERR_CODEC_MISMATCH: return "ERR_CODEC_MISMATCH";
    case ERR_PROTOCOL_VERSION: return "ERR_PROTOCOL_VERSION";
    case ERR_DISPLAY_INIT: return "ERR_DISPLAY_INIT";
    case ERR_SERVER_STOPPED: return "ERR_SERVER_STOPPED";
  }
  return "ERR_UNKNOWN";
}

enum VideoFlags : uint8_t { FLAG_KEY = 1, FLAG_PARAMS = 2 };
enum CursorFlags : uint8_t { CURSOR_SHAPE = 1 };
enum Action : uint8_t { DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3, HOVER = 4 };
enum Tool : uint8_t { FINGER = 0, STYLUS = 1, ERASER = 2, MOUSE = 3 };
enum KeyKind : uint8_t { VIRTUAL_KEY = 0, UNICODE_KEY = 1 };

#pragma pack(push, 1)
struct Header {
  uint16_t magic;
  uint8_t type;
  uint8_t flags;
  uint32_t length;
  uint64_t pts_us;
};
struct TouchEvent {
  uint8_t id, action, tool, buttons;
  float x, y, pressure, tilt_x, tilt_y;
};
struct TouchEventV1 {
  uint8_t id, action, tool, buttons;
  float x, y, pressure;
};
#pragma pack(pop)
static_assert(sizeof(Header) == kHeaderSize);
static_assert(sizeof(TouchEvent) == 24);
static_assert(sizeof(TouchEventV1) == 16);

// Windows is little-endian, as is the wire format, so structs are sent as-is.
inline std::vector<uint8_t> makeFrame(Type t, uint8_t flags, uint64_t pts,
                                      const uint8_t* payload, uint32_t len) {
  std::vector<uint8_t> out(kHeaderSize + len);
  Header h{kMagic, t, flags, len, pts};
  std::memcpy(out.data(), &h, sizeof h);
  if (len) std::memcpy(out.data() + kHeaderSize, payload, len);
  return out;
}

}  // namespace proto
