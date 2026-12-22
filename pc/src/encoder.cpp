#include "encoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/opt.h>
}
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

Encoder::~Encoder() { shutdown(); }

void Encoder::shutdown() {
  nv12Staging_.Reset();
  nv12Target_.Reset();
  processor_.Reset();
  processorEnumerator_.Reset();
  videoContext_.Reset();
  videoDevice_.Reset();
  av_packet_free(&pkt_);
  av_frame_free(&frame_);
  avcodec_free_context(&cc_);
  av_buffer_unref(&hwFrames_);
  av_buffer_unref(&hwDevice_);
  useD3D11HwFrames_ = false;
  activeBackend_.clear();
}

bool Encoder::initVideoProcessor(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h,
                                 int fps) {
  if (FAILED(dev->QueryInterface(IID_PPV_ARGS(&videoDevice_))) ||
      FAILED(ctx->QueryInterface(IID_PPV_ARGS(&videoContext_)))) {
    std::fprintf(stderr, "D3D11 video processor interfaces are unavailable\n");
    return false;
  }
  D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
  content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
  content.InputFrameRate = {static_cast<UINT>(fps), 1};
  content.InputWidth = static_cast<UINT>(w);
  content.InputHeight = static_cast<UINT>(h);
  content.OutputFrameRate = {static_cast<UINT>(fps), 1};
  content.OutputWidth = static_cast<UINT>(w);
  content.OutputHeight = static_cast<UINT>(h);
  content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
  HRESULT hr = videoDevice_->CreateVideoProcessorEnumerator(&content, &processorEnumerator_);
  if (FAILED(hr)) {
    std::fprintf(stderr, "D3D11 video processor enumerator creation failed (0x%08lx)\n",
                 static_cast<unsigned long>(hr));
    return false;
  }
  UINT inputSupport = 0, outputSupport = 0;
  hr = processorEnumerator_->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &inputSupport);
  if (FAILED(hr) || !(inputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT)) {
    std::fprintf(stderr, "D3D11 video processor does not support BGRA input\n");
    return false;
  }
  hr = processorEnumerator_->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &outputSupport);
  if (FAILED(hr) || !(outputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)) {
    std::fprintf(stderr, "D3D11 video processor does not support NV12 output\n");
    return false;
  }
  hr = videoDevice_->CreateVideoProcessor(processorEnumerator_.Get(), 0, &processor_);
  if (FAILED(hr)) {
    std::fprintf(stderr, "D3D11 video processor creation failed (0x%08lx)\n",
                 static_cast<unsigned long>(hr));
    return false;
  }

  // Convert full-range sRGB/BGRA desktop captures to BT.709 limited-range NV12
  // so Windows D3D11 output matches Android MediaCodec's HD color expectations.
  D3D11_VIDEO_PROCESSOR_COLOR_SPACE inputColorSpace{};
  inputColorSpace.Usage = 0;
  inputColorSpace.RGB_Range = 0;         // full range 0-255
  inputColorSpace.YCbCr_Matrix = 1;      // BT.709
  inputColorSpace.YCbCr_xvYCC = 0;
  inputColorSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
  videoContext_->VideoProcessorSetStreamColorSpace(processor_.Get(), 0, &inputColorSpace);
  videoContext_->VideoProcessorSetStreamAutoProcessingMode(processor_.Get(), 0, FALSE);

  D3D11_VIDEO_PROCESSOR_COLOR_SPACE outputColorSpace{};
  outputColorSpace.Usage = 0;
  outputColorSpace.RGB_Range = 0;
  outputColorSpace.YCbCr_Matrix = 1;     // BT.709
  outputColorSpace.YCbCr_xvYCC = 0;
  outputColorSpace.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
  videoContext_->VideoProcessorSetOutputColorSpace(processor_.Get(), &outputColorSpace);
  return true;
}

bool Encoder::initStagingNv12(ID3D11Device* dev, int w, int h) {
  D3D11_TEXTURE2D_DESC td{};
  td.Width = static_cast<UINT>(w);
  td.Height = static_cast<UINT>(h);
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_NV12;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&td, nullptr, &nv12Target_))) return false;

  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  if (FAILED(dev->CreateTexture2D(&td, nullptr, &nv12Staging_))) {
    nv12Target_.Reset();
    return false;
  }
  return true;
}

bool Encoder::tryOpenBackend(ID3D11Device* dev, const char* codecName, bool tryD3D11HwFrames,
                             int w, int h, int fps, int bitrateKbps) {
  const AVCodec* codec = avcodec_find_encoder_by_name(codecName);
  if (!codec) return false;

  avcodec_free_context(&cc_);
  av_buffer_unref(&hwFrames_);
  av_buffer_unref(&hwDevice_);
  nv12Target_.Reset();
  nv12Staging_.Reset();
  useD3D11HwFrames_ = false;

  if (tryD3D11HwFrames) {
    hwDevice_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!hwDevice_) return false;
    auto* dctx = (AVD3D11VADeviceContext*)((AVHWDeviceContext*)hwDevice_->data)->hwctx;
    dev->AddRef();
    dctx->device = dev;
    if (av_hwdevice_ctx_init(hwDevice_) < 0) {
      av_buffer_unref(&hwDevice_);
      return false;
    }

    hwFrames_ = av_hwframe_ctx_alloc(hwDevice_);
    if (!hwFrames_) {
      av_buffer_unref(&hwDevice_);
      return false;
    }
    auto* fc = (AVHWFramesContext*)hwFrames_->data;
    fc->format = AV_PIX_FMT_D3D11;
    fc->sw_format = AV_PIX_FMT_NV12;
    fc->width = w;
    fc->height = h;
    fc->initial_pool_size = 0;
    auto* hwctx = (AVD3D11VAFramesContext*)fc->hwctx;
    hwctx->BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (av_hwframe_ctx_init(hwFrames_) < 0) {
      av_buffer_unref(&hwFrames_);
      av_buffer_unref(&hwDevice_);
      return false;
    }
    useD3D11HwFrames_ = true;
  }

  cc_ = avcodec_alloc_context3(codec);
  if (!cc_) return false;
  cc_->width = w;
  cc_->height = h;
  cc_->time_base = {1, fps};
  cc_->framerate = {fps, 1};
  cc_->pix_fmt = useD3D11HwFrames_ ? AV_PIX_FMT_D3D11 : AV_PIX_FMT_NV12;
  if (useD3D11HwFrames_) cc_->hw_frames_ctx = av_buffer_ref(hwFrames_);
  cc_->color_primaries = AVCOL_PRI_BT709;
  cc_->color_trc = AVCOL_TRC_BT709;
  cc_->colorspace = AVCOL_SPC_BT709;
  cc_->color_range = AVCOL_RANGE_MPEG;
  cc_->bit_rate = static_cast<int64_t>(bitrateKbps) * 1000;
  cc_->rc_max_rate = cc_->bit_rate;
  cc_->rc_buffer_size = static_cast<int>(std::max<int64_t>(cc_->bit_rate / fps * 2, 256 * 1024));
  cc_->max_b_frames = 0;
  cc_->gop_size = 1 << 20;  // effectively infinite; IDR on demand
  cc_->flags |= AV_CODEC_FLAG_LOW_DELAY;

  const std::string name(codecName);
  AVDictionary* o = nullptr;
  if (name.find("_nvenc") != std::string::npos) {
    av_dict_set(&o, "preset", "p1", 0);
    av_dict_set(&o, "tune", "ull", 0);
    av_dict_set(&o, "rc", "cbr", 0);
    av_dict_set(&o, "zerolatency", "1", 0);
    av_dict_set(&o, "delay", "0", 0);
    av_dict_set(&o, "rc-lookahead", "0", 0);
    av_dict_set(&o, "forced-idr", "1", 0);
  } else if (name.find("_amf") != std::string::npos) {
    av_dict_set(&o, "usage", "ultralowlatency", 0);
    av_dict_set(&o, "quality", "speed", 0);
    av_dict_set(&o, "rc", "cbr", 0);
    av_dict_set(&o, "header_insertion_mode", "idr", 0);
  } else if (name.find("_qsv") != std::string::npos) {
    av_dict_set(&o, "preset", "veryfast", 0);
    av_dict_set(&o, "async_depth", "1", 0);
    av_dict_set(&o, "forced_idr", "1", 0);
  } else if (name.find("_mf") != std::string::npos) {
    av_dict_set(&o, "rate_control", "cbr", 0);
    av_dict_set(&o, "scenario", "live_streaming", 0);
    av_dict_set(&o, "quality", "0", 0);
  } else if (name == "libx264") {
    av_dict_set(&o, "preset", "ultrafast", 0);
    av_dict_set(&o, "tune", "zerolatency", 0);
    av_dict_set(&o, "forced-idr", "1", 0);
    av_dict_set(&o, "x264-params", "repeat-headers=1:scenecut=0:bframes=0:rc-lookahead=0", 0);
  } else if (name == "libx265") {
    av_dict_set(&o, "preset", "ultrafast", 0);
    av_dict_set(&o, "tune", "zerolatency", 0);
    av_dict_set(&o, "forced-idr", "1", 0);
    av_dict_set(&o, "x265-params",
                "repeat-headers=1:scenecut=0:bframes=0:rc-lookahead=0:log-level=error", 0);
  }

  const int rc = avcodec_open2(cc_, codec, &o);
  av_dict_free(&o);
  if (rc < 0) {
    avcodec_free_context(&cc_);
    av_buffer_unref(&hwFrames_);
    av_buffer_unref(&hwDevice_);
    useD3D11HwFrames_ = false;
    return false;
  }

  if (!useD3D11HwFrames_ && !initStagingNv12(dev, w, h)) {
    avcodec_free_context(&cc_);
    return false;
  }

  activeBackend_ = name + (useD3D11HwFrames_ ? " (D3D11)" : " (NV12)");
  return true;
}

bool Encoder::init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, int fps,
                   int bitrateKbps, bool hevc, const std::string& preferredBackend) {
  shutdown();
  ctx_ = ctx;
  width_ = w;
  height_ = h;
  forceIdr_ = true;
  frameIndex_ = 0;

  if ((w & 1) || (h & 1)) {
    std::fprintf(stderr, "NV12 encoding requires even dimensions (got %dx%d)\n", w, h);
    return false;
  }
  if (!initVideoProcessor(dev, ctx, w, h, fps)) return false;

  struct Candidate {
    const char* name;
    bool tryD3D11;
  };
  std::vector<Candidate> candidates;
  const std::string pref = preferredBackend.empty() ? "auto" : preferredBackend;
  auto addNvenc = [&] { candidates.push_back({hevc ? "hevc_nvenc" : "h264_nvenc", true}); };
  auto addAmf = [&] {
    candidates.push_back({hevc ? "hevc_amf" : "h264_amf", true});
    candidates.push_back({hevc ? "hevc_amf" : "h264_amf", false});
  };
  auto addQsv = [&] { candidates.push_back({hevc ? "hevc_qsv" : "h264_qsv", false}); };
  auto addMf = [&] { candidates.push_back({hevc ? "hevc_mf" : "h264_mf", false}); };
  auto addSw = [&] { candidates.push_back({hevc ? "libx265" : "libx264", false}); };

  if (pref == "nvenc") addNvenc();
  else if (pref == "amf") addAmf();
  else if (pref == "qsv") addQsv();
  else if (pref == "mf") addMf();
  else if (pref == "software" || pref == "x264") addSw();
  else {
    addNvenc();
    addAmf();
    addQsv();
    addMf();
    addSw();
  }

  bool opened = false;
  for (const auto& c : candidates) {
    if (tryOpenBackend(dev, c.name, c.tryD3D11, w, h, fps, bitrateKbps)) {
      opened = true;
      break;
    }
  }
  if (!opened) {
    std::fprintf(stderr,
                 "No usable %s encoder found (tried backend='%s'; checked NVENC/AMF/QSV/MF/software)\n",
                 hevc ? "HEVC" : "H.264", pref.c_str());
    return false;
  }

  frame_ = av_frame_alloc();
  pkt_ = av_packet_alloc();
  if (!frame_ || !pkt_) {
    std::fprintf(stderr, "Encoder frame or packet allocation failed\n");
    shutdown();
    return false;
  }
  if (!useD3D11HwFrames_) {
    frame_->format = AV_PIX_FMT_NV12;
    frame_->width = w;
    frame_->height = h;
    if (av_frame_get_buffer(frame_, 32) < 0) {
      std::fprintf(stderr, "Software NV12 frame allocation failed\n");
      shutdown();
      return false;
    }
  }

  std::printf("[encoder] initialized %s (%dx%d @ %d fps, %d kbps)\n",
              activeBackend_.c_str(), w, h, fps, bitrateKbps);
  return true;
}

void Encoder::setBitrate(int bitrateKbps) {
  if (!cc_ || bitrateKbps < 100) return;
  const int64_t bps = static_cast<int64_t>(bitrateKbps) * 1000;
  cc_->bit_rate = bps;
  cc_->rc_max_rate = bps;
  const int fps = cc_->framerate.num > 0 ? cc_->framerate.num : 60;
  cc_->rc_buffer_size = static_cast<int>(std::max<int64_t>(bps / fps * 2, 256 * 1024));
}

bool Encoder::encode(ID3D11Texture2D* src, uint64_t ptsUs,
                     const std::function<void(EncodedPacket&&)>& sink) {
  ID3D11Texture2D* dst = nullptr;
  if (useD3D11HwFrames_) {
    av_frame_unref(frame_);
    if (av_hwframe_get_buffer(hwFrames_, frame_, 0) < 0) return false;
    dst = (ID3D11Texture2D*)frame_->data[0];
  } else {
    if (av_frame_make_writable(frame_) < 0) return false;
    dst = nv12Target_.Get();
  }

  D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDesc{};
  inputDesc.FourCC = 0;
  inputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
  inputDesc.Texture2D.MipSlice = 0;
  inputDesc.Texture2D.ArraySlice = 0;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> inputView;
  HRESULT hr = videoDevice_->CreateVideoProcessorInputView(
      src, processorEnumerator_.Get(), &inputDesc, &inputView);
  if (FAILED(hr)) {
    std::fprintf(stderr, "D3D11 BGRA input view creation failed (0x%08lx)\n",
                 static_cast<unsigned long>(hr));
    return false;
  }

  D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc{};
  outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
  outputDesc.Texture2D.MipSlice = 0;
  Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> outputView;
  hr = videoDevice_->CreateVideoProcessorOutputView(
      dst, processorEnumerator_.Get(), &outputDesc, &outputView);
  if (FAILED(hr)) {
    std::fprintf(stderr, "D3D11 NV12 output view creation failed (0x%08lx)\n",
                 static_cast<unsigned long>(hr));
    return false;
  }

  RECT rect{0, 0, width_, height_};
  videoContext_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE, &rect);
  videoContext_->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE, &rect);
  videoContext_->VideoProcessorSetOutputTargetRect(processor_.Get(), TRUE, &rect);
  D3D11_VIDEO_PROCESSOR_STREAM stream{};
  stream.Enable = TRUE;
  stream.pInputSurface = inputView.Get();
  hr = videoContext_->VideoProcessorBlt(processor_.Get(), outputView.Get(),
                                        static_cast<UINT>(frameIndex_), 1, &stream);
  if (FAILED(hr)) {
    std::fprintf(stderr, "D3D11 BGRA-to-NV12 conversion failed (0x%08lx)\n",
                 static_cast<unsigned long>(hr));
    return false;
  }

  if (!useD3D11HwFrames_) {
    ctx_->CopyResource(nv12Staging_.Get(), nv12Target_.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = ctx_->Map(nv12Staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
      std::fprintf(stderr, "D3D11 NV12 staging map failed (0x%08lx)\n",
                   static_cast<unsigned long>(hr));
      return false;
    }
    const auto* srcBytes = static_cast<const uint8_t*>(mapped.pData);
    for (int row = 0; row < height_; ++row) {
      std::memcpy(frame_->data[0] + row * frame_->linesize[0],
                  srcBytes + row * mapped.RowPitch, static_cast<size_t>(width_));
    }
    const uint8_t* srcUv = srcBytes + static_cast<size_t>(height_) * mapped.RowPitch;
    for (int row = 0; row < height_ / 2; ++row) {
      std::memcpy(frame_->data[1] + row * frame_->linesize[1],
                  srcUv + row * mapped.RowPitch, static_cast<size_t>(width_));
    }
    ctx_->Unmap(nv12Staging_.Get(), 0);
  }

  frame_->color_primaries = AVCOL_PRI_BT709;
  frame_->color_trc = AVCOL_TRC_BT709;
  frame_->colorspace = AVCOL_SPC_BT709;
  frame_->color_range = AVCOL_RANGE_MPEG;
  frame_->pts = frameIndex_++;
  const bool forceIdr = forceIdr_.exchange(false);
  frame_->pict_type = forceIdr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
  if (forceIdr) frame_->flags |= AV_FRAME_FLAG_KEY;
  else frame_->flags &= ~AV_FRAME_FLAG_KEY;

  if (avcodec_send_frame(cc_, frame_) < 0) {
    if (forceIdr) forceIdr_ = true;
    return false;
  }
  for (;;) {
    int rc = avcodec_receive_packet(cc_, pkt_);
    if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) break;
    if (rc < 0) return false;
    EncodedPacket p;
    p.data.assign(pkt_->data, pkt_->data + pkt_->size);
    p.key = (pkt_->flags & AV_PKT_FLAG_KEY) != 0;
    p.ptsUs = ptsUs;
    av_packet_unref(pkt_);
    sink(std::move(p));
  }
  return true;
}
