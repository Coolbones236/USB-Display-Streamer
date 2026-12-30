#include "audio.h"

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

int16_t floatToPcm16(float sample) {
  const float clamped = std::clamp(sample, -1.0f, 1.0f);
  return static_cast<int16_t>(std::lrintf(clamped * 32767.0f));
}

}  // namespace

void AudioCapture::start(std::function<bool()> shouldStream, Callback onAudio) {
  stop();
  shouldStream_ = std::move(shouldStream);
  onAudio_ = std::move(onAudio);
  running_ = true;
  thread_ = std::thread(&AudioCapture::loop, this);
}

void AudioCapture::stop() {
  running_ = false;
  if (thread_.joinable()) thread_.join();
}

void AudioCapture::loop() {
  const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool comInit = SUCCEEDED(comHr);

  while (running_) {
    if (!shouldStream_ || !shouldStream_()) {
      Sleep(50);
      continue;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator)))) {
      Sleep(1000);
      continue;
    }

    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
      Sleep(1000);
      continue;
    }

    ComPtr<IAudioClient> client;
    if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(client.GetAddressOf())))) {
      Sleep(1000);
      continue;
    }

    WAVEFORMATEX* mixFormat = nullptr;
    if (FAILED(client->GetMixFormat(&mixFormat)) || !mixFormat) {
      Sleep(1000);
      continue;
    }

    const uint32_t sampleRate = mixFormat->nSamplesPerSec;
    const uint16_t srcChannels = mixFormat->nChannels;
    const uint8_t outChannels = srcChannels >= 2 ? 2 : 1;
    bool isFloat = (mixFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
    bool isPcm16 = (mixFormat->wFormatTag == WAVE_FORMAT_PCM && mixFormat->wBitsPerSample == 16);
    if (mixFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        mixFormat->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
      const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mixFormat);
      isFloat = IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
      isPcm16 = (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) != 0 &&
                 mixFormat->wBitsPerSample == 16);
    }

    constexpr REFERENCE_TIME kBufferDuration = 400000;  // 40 ms
    const HRESULT initHr = client->Initialize(
        AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, kBufferDuration, 0,
        mixFormat, nullptr);
    CoTaskMemFree(mixFormat);
    if (FAILED(initHr) || (!isFloat && !isPcm16) || srcChannels == 0) {
      Sleep(1000);
      continue;
    }

    ComPtr<IAudioCaptureClient> capture;
    if (FAILED(client->GetService(IID_PPV_ARGS(&capture))) || FAILED(client->Start())) {
      Sleep(1000);
      continue;
    }

    std::vector<int16_t> pcm;
    while (running_ && shouldStream_ && shouldStream_()) {
      UINT32 packetFrames = 0;
      HRESULT hr = capture->GetNextPacketSize(&packetFrames);
      if (FAILED(hr)) break;
      if (packetFrames == 0) {
        Sleep(5);
        continue;
      }

      while (packetFrames > 0 && running_) {
        BYTE* data = nullptr;
        UINT32 numFrames = 0;
        DWORD flags = 0;
        hr = capture->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
        if (FAILED(hr)) {
          packetFrames = 0;
          break;
        }

        if (numFrames > 0 && !(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data && onAudio_) {
          pcm.resize(static_cast<size_t>(numFrames) * outChannels);
          if (isFloat) {
            const auto* f = reinterpret_cast<const float*>(data);
            for (UINT32 i = 0; i < numFrames; ++i) {
              const float* frame = f + static_cast<size_t>(i) * srcChannels;
              if (outChannels == 1) {
                pcm[i] = floatToPcm16(frame[0]);
              } else if (srcChannels == 2) {
                pcm[i * 2] = floatToPcm16(frame[0]);
                pcm[i * 2 + 1] = floatToPcm16(frame[1]);
              } else {
                // Fold center (channel 2) into L/R when downmixing multichannel audio.
                const float center = srcChannels >= 3 ? frame[2] * 0.707f : 0.0f;
                pcm[i * 2] = floatToPcm16(frame[0] + center);
                pcm[i * 2 + 1] = floatToPcm16(frame[1] + center);
              }
            }
          } else {
            const auto* s = reinterpret_cast<const int16_t*>(data);
            for (UINT32 i = 0; i < numFrames; ++i) {
              const int16_t* frame = s + static_cast<size_t>(i) * srcChannels;
              if (outChannels == 1) {
                pcm[i] = frame[0];
              } else {
                pcm[i * 2] = frame[0];
                pcm[i * 2 + 1] = frame[1];
              }
            }
          }
          bool hasSignal = false;
          for (int16_t sample : pcm) {
            if (sample > 1 || sample < -1) {
              hasSignal = true;
              break;
            }
          }
          if (hasSignal) {
            onAudio_(sampleRate, outChannels, pcm.data(), pcm.size());
          }
        }

        capture->ReleaseBuffer(numFrames);
        if (FAILED(capture->GetNextPacketSize(&packetFrames))) {
          packetFrames = 0;
          break;
        }
      }
      if (FAILED(hr)) break;
    }
    client->Stop();
  }

  if (comInit) CoUninitialize();
}
