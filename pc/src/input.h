#pragma once
#include <windows.h>
#include <map>
#include <mutex>
#include <set>
#include "protocol.h"

// Injects touch / pen events into Windows, mapped onto one monitor rectangle.
class InputInjector {
 public:
  InputInjector() = default;
  InputInjector(const InputInjector&) = delete;
  InputInjector& operator=(const InputInjector&) = delete;
  ~InputInjector();
  bool init();
  void setTarget(const RECT& virtualRect) {
    std::lock_guard<std::mutex> lock(targetMu_);
    target_ = virtualRect;
  }
  void handle(const proto::TouchEvent* ev, int count);
  void scroll(float x, float y, float cursorX, float cursorY);
  void key(uint8_t kind, uint16_t code, bool down);
  void releaseAll();

 private:
  POINT map(float nx, float ny) const;
  void injectMouse(const proto::TouchEvent& e);
  void injectTouch(const proto::TouchEvent& e);
  void injectPen(const proto::TouchEvent& e);
  mutable std::mutex targetMu_;
  RECT target_{};
  HSYNTHETICPOINTERDEVICE touch_ = nullptr;
  HSYNTHETICPOINTERDEVICE pen_ = nullptr;
  bool mouseLeftDown_ = false, mouseRightDown_ = false;
  bool penInContact_ = false;
  POINTER_TYPE_INFO lastPen_{};
  std::map<uint8_t, POINTER_TOUCH_INFO> activeTouches_;
  std::set<uint16_t> downKeys_;
};
