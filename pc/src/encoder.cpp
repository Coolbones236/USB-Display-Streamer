#include "encoder.h"


extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/opt.h>
}
#include <cstdio>

Encoder::~Encoder() { shutdown(); }

void Encoder::shutdown() {
  processor_.Reset();
  processorEnumerator_.Reset();
  videoContext_.Reset();
  videoDevice_.Reset();
  av_packet_free(&pkt_);
  av_frame_free(&frame_);
  avcodec_free_context(&cc_);
  av_buffer_unref(&hwFrames_);
  av_buffer_unref(&hwDevice_);
}

bool Encoder::init(ID3D11Device* dev, ID3D11DeviceContext* ctx, int w, int h, int fps,
                   int bitrateKbps, bool hevc) {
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

  const AVCodec* codec = avcodec_find_encoder_by_name(hevc ? "hevc_nvenc" : "h264_nvenc");
  if (!codec) { std::fprintf(stderr, "NVENC encoder not found in this FFmpeg build\n"); return false; }

  // Wrap OUR D3D11 device so frames never leave the GPU.
  hwDevice_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
  if (!hwDevice_) return false;
  auto* dctx = (AVD3D11VADeviceContext*)((AVHWDeviceContext*)hwDevice_->data)->hwctx;
  dev->AddRef();
  dctx->device = dev;
  if (av_hwdevice_ctx_init(hwDevice_) < 0) return false;

  hwFrames_ = av_hwframe_ctx_alloc(hwDevice_);
  if (!hwFrames_) {
    std::fprintf(stderr, "D3D11 NV12 frame pool allocation failed\n");
    return false;
  }
  auto* fc = (AVHWFramesContext*)hwFrames_->data;
  fc->format = AV_PIX_FMT_D3D11;
  // The video processor writes NV12 surfaces for both H.264 and HEVC.
  fc->sw_format = AV_PIX_FMT_NV12;
  fc->width = w;
  fc->height = h;
  // Use individual textures: some D3D11 drivers reject render-target arrays
  // larger than two slices, while FFmpeg's dynamic pool reuses single textures.
  fc->initial_pool_size = 0;
  auto* hwctx = (AVD3D11VAFramesContext*)fc->hwctx;
  hwctx->BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  int rc = av_hwframe_ctx_init(hwFrames_);
  if (rc < 0) {
    char err[128];
    av_strerror(rc, err, sizeof err);
    std::fprintf(stderr, "NV12 D3D11 frame pool initialization failed: %s\n", err);
    return false;
  }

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

  cc_ = avcodec_alloc_context3(codec);
  if (!cc_) {
    std::fprintf(stderr, "NVENC context allocation failed\n");
    return false;
  }
  cc_->width = w;
  cc_->height = h;
  cc_->time_base = {1, fps};
  cc_->framerate = {fps, 1};
  cc_->pix_fmt = AV_PIX_FMT_D3D11;
  cc_->hw_frames_ctx = av_buffer_ref(hwFrames_);
  cc_->bit_rate = (int64_t)bitrateKbps * 1000;
  cc_->rc_max_rate = cc_->bit_rate;
  cc_->rc_buffer_size = cc_->bit_rate / fps * 2;  // ~2 frames of VBV = tight latency
  cc_->max_b_frames = 0;
  cc_->gop_size = 1 << 20;  // effectively infinite; IDR on demand
  cc_->flags |= AV_CODEC_FLAG_LOW_DELAY;
  // GLOBAL_HEADER is deliberately NOT set: NVENC then repeats SPS/PPS(/VPS) in-band on every IDR,
  // which is what the Android decoder needs after a mid-stream (re)connect.

  AVDictionary* o = nullptr;
  av_dict_set(&o, "preset", "p1", 0);          // fastest
  av_dict_set(&o, "tune", "ull", 0);           // ultra low latency
  av_dict_set(&o, "rc", "cbr", 0);
  av_dict_set(&o, "zerolatency", "1", 0);
  av_dict_set(&o, "delay", "0", 0);
  av_dict_set(&o, "rc-lookahead", "0", 0);
  av_dict_set(&o, "forced-idr", "1", 0);
  rc = avcodec_open2(cc_, codec, &o);
  av_dict_free(&o);
  if (rc < 0) {
    char err[128];
    av_strerror(rc, err, sizeof err);
    std::fprintf(stderr, "avcodec_open2 failed: %s\n", err);
    return false;
  }
  frame_ = av_frame_alloc();
  pkt_ = av_packet_alloc();
  if (!frame_ || !pkt_) {
    std::fprintf(stderr, "Encoder frame or packet allocation failed\n");
    return false;
  }
  return true;
}

bool Encoder::encode(ID3D11Texture2D* src, uint64_t ptsUs,
                     const std::function<void(EncodedPacket&&)>& sink) {
  av_frame_unref(frame_);
  if (av_hwframe_get_buffer(hwFrames_, frame_, 0) < 0) return false;

  // FFmpeg stores the D3D11 texture in data[0]; the dynamic pool uses single textures.
  auto* dst = (ID3D11Texture2D*)frame_->data[0];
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

  frame_->pts = frameIndex_++;
  const bool forceIdr = forceIdr_.exchange(false);
  frame_->pict_type = forceIdr ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
  if (forceIdr) frame_->flags |= AV_FRAME_FLAG_KEY;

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
