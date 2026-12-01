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
  forceIdr_ = true;
  frameIndex_ = 0;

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
  auto* fc = (AVHWFramesContext*)hwFrames_->data;
  fc->format = AV_PIX_FMT_D3D11;
  // TODO(verify): NVENC accepts BGR0 D3D11 frames on current FFmpeg. If init fails, switch to
  // NV12 and convert with a D3D11 video processor (ID3D11VideoContext::VideoProcessorBlt).
  fc->sw_format = AV_PIX_FMT_BGR0;
  fc->width = w;
  fc->height = h;
  fc->initial_pool_size = 4;
  auto* hwctx = (AVD3D11VAFramesContext*)fc->hwctx;
  hwctx->BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  if (av_hwframe_ctx_init(hwFrames_) < 0) return false;

  cc_ = avcodec_alloc_context3(codec);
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
  av_dict_set(&o, "forced-idr", "1", 0);
  int rc = avcodec_open2(cc_, codec, &o);
  av_dict_free(&o);
  if (rc < 0) {
    char err[128];
    av_strerror(rc, err, sizeof err);
    std::fprintf(stderr, "avcodec_open2 failed: %s\n", err);
    return false;
  }
  frame_ = av_frame_alloc();
  pkt_ = av_packet_alloc();
  return true;
}

bool Encoder::encode(ID3D11Texture2D* src, uint64_t ptsUs,
                     const std::function<void(EncodedPacket&&)>& sink) {
  av_frame_unref(frame_);
  if (av_hwframe_get_buffer(hwFrames_, frame_, 0) < 0) return false;

  // frame_->data[0] = ID3D11Texture2D (array), frame_->data[1] = array slice index.
  auto* dst = (ID3D11Texture2D*)frame_->data[0];
  UINT slice = (UINT)(intptr_t)frame_->data[1];
  ctx_->CopySubresourceRegion(dst, slice, 0, 0, 0, src, 0, nullptr);

  frame_->pts = frameIndex_++;
  frame_->pict_type = forceIdr_ ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
  forceIdr_ = false;

  if (avcodec_send_frame(cc_, frame_) < 0) return false;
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
