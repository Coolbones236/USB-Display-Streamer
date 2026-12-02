#pragma once
#include <d3d11.h>
#include <d3d11video.h>
#include <wrl/client.h>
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
  // Converts `src` (BGRA desktop texture) to NV12 and encodes it on the GPU.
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
  Microsoft::WRL::ComPtr<ID3D11VideoDevice> videoDevice_;
  Microsoft::WRL::ComPtr<ID3D11VideoContext> videoContext_;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> processorEnumerator_;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessor> processor_;
  int width_ = 0, height_ = 0;
  std::atomic<bool> forceIdr_{true};  // set from the network thread
  int64_t frameIndex_ = 0;
};
