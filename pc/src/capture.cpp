#include "capture.h"
#include <algorithm>

using Microsoft::WRL::ComPtr;

bool Capture::init(const std::wstring& gdiName) {
  lastFrame_.Reset();
  dup_.Reset();
  ctx_.Reset();
  dev_.Reset();

  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

  // Find the adapter + output whose GDI name matches the virtual monitor.
  ComPtr<IDXGIAdapter1> adapter;
  ComPtr<IDXGIOutput> output;
  for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
    for (UINT o = 0;; ++o) {
      ComPtr<IDXGIOutput> out;
      if (adapter->EnumOutputs(o, &out) == DXGI_ERROR_NOT_FOUND) break;
      DXGI_OUTPUT_DESC d{};
      out->GetDesc(&d);
      if (gdiName == d.DeviceName) {
        output = out;
        break;
      }
    }
    if (output) break;
    adapter.Reset();
  }
  if (!output) return false;

  // NOTE: Desktop Duplication needs the device on the adapter that owns the output.
  // IDD virtual monitors are typically attached to the primary GPU, which is what we want for NVENC.
  D3D_FEATURE_LEVEL fl;
  if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &dev_, &fl, &ctx_)))
    return false;

  ComPtr<ID3D10Multithread> mt;
  if (SUCCEEDED(dev_.As(&mt))) mt->SetMultithreadProtected(TRUE);  // FFmpeg shares this device

  ComPtr<IDXGIOutput1> out1;
  if (FAILED(output.As(&out1))) return false;
  if (FAILED(out1->DuplicateOutput(dev_.Get(), &dup_))) return false;

  DXGI_OUTDUPL_DESC dd{};
  dup_->GetDesc(&dd);
  w_ = dd.ModeDesc.Width;
  h_ = dd.ModeDesc.Height;
  return true;
}

int Capture::acquire(UINT timeoutMs, ID3D11Texture2D** tex) {
  if (!dup_) return -1;
  *tex = nullptr;
  releaseFrame();
  DXGI_OUTDUPL_FRAME_INFO info{};
  ComPtr<IDXGIResource> res;
  HRESULT hr = dup_->AcquireNextFrame(timeoutMs, &info, &res);
  if (hr == DXGI_ERROR_WAIT_TIMEOUT) return 0;
  if (FAILED(hr)) return -1;  // ACCESS_LOST (mode change, UAC, lock screen) -> caller re-inits
  frameHeld_ = true;
  ComPtr<ID3D11Texture2D> t;
  if (FAILED(res.As(&t))) { releaseFrame(); return -1; }
  D3D11_TEXTURE2D_DESC desc{};
  t->GetDesc(&desc);
  desc.BindFlags = 0;
  desc.MiscFlags = 0;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.CPUAccessFlags = 0;
  const bool needsBaseline = !lastFrame_ || [&] {
    D3D11_TEXTURE2D_DESC cachedDesc{};
    lastFrame_->GetDesc(&cachedDesc);
    return cachedDesc.Width != desc.Width || cachedDesc.Height != desc.Height ||
        cachedDesc.Format != desc.Format;
  }();
  if (info.LastPresentTime.QuadPart == 0 && !needsBaseline) {
    releaseFrame();  // Cursor-only update: the desktop image did not change.
    return 0;
  }
  ComPtr<ID3D11Texture2D> cached;
  if (needsBaseline) {
    if (FAILED(dev_->CreateTexture2D(&desc, nullptr, &cached))) {
      releaseFrame();
      return -1;
    }
    lastFrame_ = cached;
  }
  ctx_->CopyResource(lastFrame_.Get(), t.Get());
  *tex = t.Detach();  // caller must Release() after use
  return 1;
}

bool Capture::captureBaselineFromGdi(const RECT& monitorRect) {
  if (!dev_ || w_ <= 0 || h_ <= 0) return false;
  HDC screenDc = GetDC(nullptr);
  if (!screenDc) return false;
  HDC memDc = CreateCompatibleDC(screenDc);
  if (!memDc) {
    ReleaseDC(nullptr, screenDc);
    return false;
  }

  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = w_;
  bmi.bmiHeader.biHeight = -h_;  // top-down BGRA
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;

  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!bmp || !bits) {
    if (bmp) DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return false;
  }

  HGDIOBJ oldObj = SelectObject(memDc, bmp);
  const int srcW = std::max<int>(1, static_cast<int>(monitorRect.right - monitorRect.left));
  const int srcH = std::max<int>(1, static_cast<int>(monitorRect.bottom - monitorRect.top));
  BOOL bltOk = FALSE;
  if (srcW == w_ && srcH == h_) {
    bltOk = BitBlt(memDc, 0, 0, w_, h_, screenDc, monitorRect.left, monitorRect.top,
                   SRCCOPY | CAPTUREBLT);
  } else {
    SetStretchBltMode(memDc, HALFTONE);
    bltOk = StretchBlt(memDc, 0, 0, w_, h_, screenDc, monitorRect.left, monitorRect.top,
                       srcW, srcH, SRCCOPY | CAPTUREBLT);
  }

  bool ok = false;
  if (bltOk) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w_);
    desc.Height = static_cast<UINT>(h_);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = bits;
    initData.SysMemPitch = static_cast<UINT>(w_) * 4;
    ComPtr<ID3D11Texture2D> baseline;
    if (SUCCEEDED(dev_->CreateTexture2D(&desc, &initData, &baseline))) {
      lastFrame_ = baseline;
      ok = true;
    }
  }

  SelectObject(memDc, oldObj);
  DeleteObject(bmp);
  DeleteDC(memDc);
  ReleaseDC(nullptr, screenDc);
  return ok;
}

void Capture::releaseFrame() {
  if (frameHeld_ && dup_) dup_->ReleaseFrame();
  frameHeld_ = false;
}
