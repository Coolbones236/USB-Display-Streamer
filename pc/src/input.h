#pragma once
#include <windows.h>
#include "protocol.h"

// Injects touch / pen events into Windows, mapped onto one monitor rectangle.
class InputInjector {
 public:
  bool init();
  void setTarget(const RECT& virtualRect) { target_ = virtualRect; }
  void handle(const proto::TouchEvent* ev, int count);

 private:
  POINT map(float nx, float ny) const;
  void injectMouse(const proto::TouchEvent& e);
  void injectTouch(const proto::TouchEvent& e);
  void injectPen(const proto::TouchEvent& e);
  RECT target_{};
  HSYNTHETICPOINTERDEVICE pen_ = nullptr;
  bool touchOk_ = false;
  bool mouseLeftDown_ = false;
};
