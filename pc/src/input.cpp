#include "input.h"
#include <algorithm>
#include <map>
#include <vector>

bool InputInjector::init() {
  touchOk_ = InitializeTouchInjection(10, TOUCH_FEEDBACK_NONE) != FALSE;
  pen_ = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_NONE);  // Win10 1809+
  return touchOk_;
}

POINT InputInjector::map(float nx, float ny) const {
  nx = std::clamp(nx, 0.f, 1.f);
  ny = std::clamp(ny, 0.f, 1.f);
  LONG w = target_.right - target_.left, h = target_.bottom - target_.top;
  return {target_.left + (LONG)(nx * (w - 1)), target_.top + (LONG)(ny * (h - 1))};
}

void InputInjector::handle(const proto::TouchEvent* ev, int n) {
  for (int i = 0; i < n; ++i) {
    if (ev[i].tool == proto::FINGER) injectTouch(ev[i]);
    else injectPen(ev[i]);
  }
}

void InputInjector::injectTouch(const proto::TouchEvent& e) {
  if (!touchOk_) return;
  // Windows needs the full set of active contacts in each call; track them.
  static std::map<uint8_t, POINTER_TOUCH_INFO> active;

  POINT p = map(e.x, e.y);
  POINTER_TOUCH_INFO info{};
  info.pointerInfo.pointerType = PT_TOUCH;
  info.pointerInfo.pointerId = e.id;
  info.pointerInfo.ptPixelLocation = p;
  info.touchFlags = TOUCH_FLAG_NONE;
  info.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_ORIENTATION | TOUCH_MASK_PRESSURE;
  info.orientation = 90;
  info.pressure = 32000;
  info.rcContact = {p.x - 2, p.y - 2, p.x + 2, p.y + 2};

  switch (e.action) {
    case proto::DOWN:
      info.pointerInfo.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
      active[e.id] = info;
      break;
    case proto::MOVE:
      if (!active.count(e.id)) return;
      info.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
      active[e.id] = info;
      break;
    default:  // UP / CANCEL
      if (!active.count(e.id)) return;
      info.pointerInfo.pointerFlags = POINTER_FLAG_UP;
      if (e.action == proto::CANCEL) info.pointerInfo.pointerFlags |= POINTER_FLAG_CANCELED;
      active[e.id] = info;
      break;
  }
  std::vector<POINTER_TOUCH_INFO> all;
  for (auto& [id, i] : active) all.push_back(i);
  InjectTouchInput((UINT32)all.size(), all.data());
  if (e.action == proto::UP || e.action == proto::CANCEL) active.erase(e.id);
}

void InputInjector::injectPen(const proto::TouchEvent& e) {
  if (!pen_) { injectTouch(e); return; }  // old Windows: fall back to touch
  POINT p = map(e.x, e.y);
  POINTER_TYPE_INFO ti{};
  ti.type = PT_PEN;
  auto& pi = ti.penInfo;
  pi.pointerInfo.pointerType = PT_PEN;
  pi.pointerInfo.pointerId = 0;
  pi.pointerInfo.ptPixelLocation = p;
  pi.penMask = PEN_MASK_PRESSURE;
  pi.pressure = (UINT32)(std::clamp(e.pressure, 0.f, 1.f) * 1024);
  if (e.tool == proto::ERASER) pi.penFlags |= PEN_FLAG_ERASER;
  if (e.buttons & 1) pi.penFlags |= PEN_FLAG_BARREL;

  switch (e.action) {
    case proto::HOVER:
      pi.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE;
      break;
    case proto::DOWN:
      pi.pointerInfo.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
      break;
    case proto::MOVE:
      pi.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
      break;
    default:
      pi.pointerInfo.pointerFlags = POINTER_FLAG_UP;
      break;
  }
  InjectSyntheticPointerInput(pen_, &ti, 1);
}
