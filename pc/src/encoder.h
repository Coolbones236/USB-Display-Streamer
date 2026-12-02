#pragma once
#include <d3d11.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

struct AVCodecContext;
struct AVBufferRef;
struct AVFrame;
struct AVPacket;

struct EncodedPacket {
  std::vector<uint8_t> data;  // Annex-B
  bool key = false;
  uint64_t ptsUs = 0;
};

// NVENC (h264_nvenc / hevc_nvenc) fed by D3D11 hardware frames: no CPU copies.
class Encoder {
 public:
  ~Encoder();
  bool init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, int fps, int bitrateKbps,
            bool hevc);
  // Copies `src` (BGRA desktop texture) into an encoder frame and encodes it.
  // Calls `sink` for each resulting packet. Returns false on a fatal error.
  bool encode(ID3D11Texture2D* src, uint64_t ptsUs, const std::function<void(EncodedPacket&&)>& sink);
  void requestKeyframe() { forceIdr_ = true; }
  bool keyframePending() const { return forceIdr_.load(); }

 private:
  void shutdown();
  AVCodecContext* cc_ = nullptr;
  AVBufferRef* hwDevice_ = nullptr;
  AVBufferRef* hwFrames_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVPacket* pkt_ = nullptr;
  ID3D11DeviceContext* ctx_ = nullptr;
  std::atomic<bool> forceIdr_{true};  // set from the network thread
  int64_t frameIndex_ = 0;
};
