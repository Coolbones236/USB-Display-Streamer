#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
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

// Hardware-accelerated encoder (NVENC -> AMF -> QSV -> Media Foundation -> software x264/x265)
// using D3D11 Video Processor for GPU BGRA->NV12 conversion.
class Encoder {
 public:
  ~Encoder();
  bool init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, int fps, int bitrateKbps,
            bool hevc, const std::string& preferredBackend = "auto");
  // Converts `src` (BGRA desktop texture) to NV12 and encodes it.
  // Calls `sink` for each resulting packet. Returns false on a fatal error.
  bool encode(ID3D11Texture2D* src, uint64_t ptsUs, const std::function<void(EncodedPacket&&)>& sink);
  // Adjusts target bitrate dynamically for adaptive streaming without rebuilding the encoder.
  void setBitrate(int bitrateKbps);
  void requestKeyframe() { forceIdr_ = true; }
  bool keyframePending() const { return forceIdr_.load(); }
  const std::string& activeBackend() const { return activeBackend_; }

 private:
  void shutdown();
  bool initVideoProcessor(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, int fps);
  bool initStagingNv12(ID3D11Device* dev, int w, int h);
  bool tryOpenBackend(ID3D11Device* dev, const char* codecName, bool tryD3D11HwFrames, int w, int h,
                      int fps, int bitrateKbps);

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
  Microsoft::WRL::ComPtr<ID3D11Texture2D> nv12Target_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> nv12Staging_;
  bool useD3D11HwFrames_ = false;
  std::string activeBackend_;
  int width_ = 0, height_ = 0;
  std::atomic<bool> forceIdr_{true};  // set from the network thread
  int64_t frameIndex_ = 0;
};
