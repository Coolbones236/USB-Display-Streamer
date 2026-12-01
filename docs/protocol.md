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
| 0x01 | HELLO  | A→PC | `u16 width, u16 height, u16 refresh_hz, u8 codec_mask` (bit0 H.264, bit1 HEVC) |
| 0x02 | CONFIG | PC→A | `u8 codec (0=H264,1=HEVC), u16 width, u16 height, u16 fps, u32 bitrate_kbps` |
| 0x03 | VIDEO  | PC→A | Annex-B NAL units. flags: bit0 = keyframe, bit1 = contains SPS/PPS/VPS |
| 0x04 | PING   | both | `u64 echo_token` (sender's pts_us) |
| 0x05 | PONG   | both | same payload as the PING it answers |
| 0x06 | REQ_IDR| A→PC | empty. Android asks for a keyframe (after decoder reset / corruption) |
| 0x10 | TOUCH  | A→PC | `u8 count` then `count` x 16-byte events |

## Touch event (16 bytes)

| Offset | Size | Field    | Notes |
|-------:|-----:|----------|-------|
| 0      | 1    | id       | pointer id |
| 1      | 1    | action   | 0 down, 1 move, 2 up, 3 cancel, 4 hover |
| 2      | 1    | tool     | 0 finger, 1 stylus, 2 eraser, 3 mouse |
| 3      | 1    | buttons  | bit0 = stylus barrel button |
| 4      | 4    | x        | float32, normalized [0,1] across the video surface |
| 8      | 4    | y        | float32, normalized [0,1] |
| 12     | 4    | pressure | float32 [0,1] |

The PC maps (x, y) to the virtual monitor rectangle in virtual-screen coordinates. Mouse hover
and button events move/click the Windows mouse pointer and show a matching cursor over the video
on the tablet; finger and pen events retain touch/pen injection behavior.

## Session flow

1. Android connects, sends HELLO.
2. PC replies CONFIG, then forces an IDR keyframe with parameter sets.
3. PC streams VIDEO; both sides exchange PING/PONG every second for RTT.
4. On disconnect (either side) the PC returns to `accept()`; Android retries every 1 s.

## Latency rules

- Zero B-frames, no lookahead, infinite GOP with on-demand IDR (REQ_IDR) or periodic intra refresh.
- The PC keeps at most 2 encoded frames queued. If the socket backs up, drop stale
  frames and request an IDR so the decoder resyncs.
