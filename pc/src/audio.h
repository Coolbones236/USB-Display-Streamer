#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>

// Captures Windows system audio via WASAPI loopback and delivers 16-bit PCM frames.
class AudioCapture {
 public:
  using Callback = std::function<void(uint32_t sampleRate, uint8_t channels,
                                      const int16_t* samples, size_t sampleCount)>;

  AudioCapture() = default;
  AudioCapture(const AudioCapture&) = delete;
  AudioCapture& operator=(const AudioCapture&) = delete;
  ~AudioCapture() { stop(); }

  void start(std::function<bool()> shouldStream, Callback onAudio);
  void stop();

 private:
  void loop();

  std::function<bool()> shouldStream_;
  Callback onAudio_;
  std::atomic<bool> running_{false};
  std::thread thread_;
};
