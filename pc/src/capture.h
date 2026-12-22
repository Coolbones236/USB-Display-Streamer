#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <string>

// DXGI Desktop Duplication on one specific output (matched by GDI device name).
class Capture {
 public:
  bool init(const std::wstring& gdiName);

  // Waits up to timeoutMs for a new frame. On success `tex` is the desktop image
  // (valid until releaseFrame()). Returns 1 = new frame, 0 = timeout, -1 = fatal (re-init needed).
  int acquire(UINT timeoutMs, ID3D11Texture2D** tex);
  // Populates `lastFrame_` via GDI BitBlt when the virtual display is idle on connect.
  bool captureBaselineFromGdi(const RECT& monitorRect);
  void releaseFrame();
  ID3D11Texture2D* lastFrame() const { return lastFrame_.Get(); }

  ID3D11Device* device() const { return dev_.Get(); }
  ID3D11DeviceContext* context() const { return ctx_.Get(); }
  int width() const { return w_; }
  int height() const { return h_; }

 private:
  Microsoft::WRL::ComPtr<ID3D11Device> dev_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
  Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> lastFrame_;
  bool frameHeld_ = false;
  int w_ = 0, h_ = 0;
};
