# Wire Protocol (v1)

Transport: single TCP connection. The PC **listens** on `127.0.0.1:<port>` (default 27183).
The tablet connects to its own `127.0.0.1:<port>`, which `adb reverse tcp:<port> tcp:<port>`
forwards to the PC. All integers are **little-endian**.

## Frame header (16 bytes)

| Offset | Size | Field    | Notes                                   |
|-------:|-----:|----------|-----------------------------------------|
| 0      | 2    | magic    | `0x5544` ("UD")                         |
| 2      | 1    | type     | see below                               |
| 3      | 1    | flags    | type-specific                           |
| 4      | 4    | length   | payload bytes following the header      |
| 8      | 8    | pts_us   | sender timestamp, microseconds (monotonic) |

## Message types

| Type | Name   | Dir  | Payload |
|-----:|--------|------|---------|
| 0x01 | HELLO  | A→PC | `u16 width, u16 height, u16 refresh_hz, u8 codec_mask` (bit0 H.264, bit1 HEVC), optional `u8 token[16]`. `flags` bit0 (`FLAG_HELLO_CRYPTO`) advertises AES-128-GCM support |
| 0x02 | CONFIG | PC→A | `u8 codec (0=H264,1=HEVC), u16 width, u16 height, u16 fps, u32 bitrate_kbps, u16 port` |
| 0x03 | VIDEO  | PC→A | Annex-B NAL units. flags: bit0 = keyframe, bit1 = contains SPS/PPS/VPS |
| 0x04 | PING   | both | `u64 echo_token` (sender's pts_us) |
| 0x05 | PONG   | both | same payload as the PING it answers |
| 0x06 | REQ_IDR| A→PC | empty. Android asks for a keyframe (after decoder reset / corruption) |
| 0x07 | REJECT | PC→A | `u8 reason_code` (`1=ERR_BAD_TOKEN, 2=ERR_CODEC_MISMATCH, 3=ERR_PROTOCOL_VERSION, 4=ERR_DISPLAY_INIT, 5=ERR_SERVER_STOPPED`) + optional UTF-8 detail |
| 0x08 | ENC_FRAME | both | AES-128-GCM encrypted standard frame (`ciphertext \|\| tag[16]`). Nonce: `u8 dir (0=PC→A, 1=A→PC), u8[3] 0, u64 counter_le` |
| 0x09 | CRYPTO_INIT | PC→A | `u8 cipher (1=AES-128-GCM), u8 session_salt[12]`. Session key = `SHA256(token \|\| salt)[0..15]` |
| 0x10 | TOUCH  | A→PC | legacy `u8 count` then `count` x 16-byte events |
| 0x11 | SCROLL | A→PC | `f32 wheel_x, f32 wheel_y, f32 cursor_x, f32 cursor_y` |
| 0x12 | KEY    | A→PC | `u8 kind, u16 code, u8 down` (kind: 0 virtual key, 1 UTF-16 code unit) |
| 0x14 | TOUCH_EXT | A→PC | `u8 count` then `count` x 24-byte touch/pen events |
| 0x20 | CURSOR | PC→A | normalized position, visibility, hotspot, and optional RGBA cursor bitmap |
| 0x21 | AUDIO  | PC→A | `u32 sample_rate, u8 channels (1|2), u8 bits_per_sample (16)` then signed PCM16LE samples |

## Legacy touch event (16 bytes)

| Offset | Size | Field    | Notes |
|-------:|-----:|----------|-------|
| 0      | 1    | id       | pointer id |
| 1      | 1    | action   | 0 down, 1 move, 2 up, 3 cancel, 4 hover |
| 2      | 1    | tool     | 0 finger, 1 stylus, 2 eraser, 3 mouse |
| 3      | 1    | buttons  | bit0 = stylus barrel button |
| 4      | 4    | x        | float32, normalized [0,1] across the video surface |
| 8      | 4    | y        | float32, normalized [0,1] |
| 12     | 4    | pressure | float32 [0,1] |

## Extended touch/pen event (24 bytes)

The first 16 bytes retain the legacy layout. The extension adds:

| Offset | Size | Field | Notes |
|-------:|-----:|-------|-------|
| 16     | 4    | tilt_x | float32 degrees, -90..90 |
| 20     | 4    | tilt_y | float32 degrees, -90..90 |

`buttons` bit 0 is the stylus barrel button; for `TOOL_MOUSE`, bit 0 means left and bit 1 means
right mouse button. The PC maps (x, y) to the virtual monitor rectangle. Finger and pen events
are injected as native `PT_TOUCH`/`PT_PEN` pointers, including normalized pressure and pen tilt.
Mouse events move/click the Windows pointer. `SCROLL` carries
signed wheel notches and the normalized cursor position to scroll under (positive y scrolls up;
positive x scrolls right). A `KEY` down event must be
paired with an up event; Unicode codes are UTF-16 code units.

## Cursor payload

The first 17 bytes are `f32 x, f32 y, u8 visible, u16 width, u16 height, u16 hotspot_x, u16 hotspot_y`.
Position is the Windows cursor hotspot normalized to the captured monitor rectangle. When the
header flag bit 0 (`CURSOR_SHAPE`) is set, the payload is followed by `width * height` RGBA pixels
(four bytes per pixel, row-major); zero dimensions select the tablet fallback pointer. Without that
flag, the shape fields and bitmap are unchanged/omitted, allowing low-bandwidth position updates.
Dimensions are limited to 256x256.

## Session flow

1. Android connects to the configured port and sends HELLO. Its codec mask advertises H.264 and/or
   HEVC only when a matching MediaCodec decoder is available. When `[net] token_required` is enabled
   (default, and always enforced when `bind_address != 127.0.0.1`), HELLO must include the 16-byte
   pairing token (`23` bytes total) matching the PC's per-user token at
   `%LOCALAPPDATA%\usb-display\token`. On handshake failure (missing/wrong token, unsupported codec
   with no fallback, invalid HELLO, or unready display/capture/encoder), the PC sends a `REJECT`
   (`0x07`) frame with a structured reason code and UTF-8 detail before closing the socket so
   Android can display the exact failure immediately.
2. PC replies CONFIG, including the listener port, then forces an IDR keyframe with parameter sets
   and sends cursor updates. A requested IDR uses the most recently captured desktop image even if
   the desktop has remained static.
3. PC streams VIDEO; both sides exchange PING/PONG every second for RTT.
   If the captured size changes, the PC disconnects so the reconnect delivers a new CONFIG.
4. On disconnect (either side) the PC returns to `accept()`; Android retries every 1 s and shows
   waiting/reconnecting status. Android requests IDR after decoder/surface reset, malformed video,
   or a prolonged output stall.

## Latency rules

- Zero B-frames, no lookahead, infinite GOP with on-demand IDR (REQ_IDR) or periodic intra refresh.
- The PC keeps at most 2 encoded frames queued. If the socket backs up, drop stale
  frames and request an IDR so the decoder resyncs.
- Port defaults to 27183. `scripts/run.ps1` reads `[net] port`, forwards that port to Android when
  launching the app, creates the matching `adb reverse`, and starts the PC with the selected
  `--serial`. When launched manually, Android uses the port extra if supplied or 27183 otherwise.
