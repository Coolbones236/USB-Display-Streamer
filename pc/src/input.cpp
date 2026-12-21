#include "input.h"
#include <algorithm>
#include <map>
#include <vector>

static constexpr UINT32 kMaxTouchPointers = 10;

InputInjector::~InputInjector() {
  releaseAll();
  if (touch_) DestroySyntheticPointerDevice(touch_);
  if (pen_) DestroySyntheticPointerDevice(pen_);
}

bool InputInjector::init() {
  touch_ = CreateSyntheticPointerDevice(PT_TOUCH, kMaxTouchPointers, POINTER_FEEDBACK_NONE);
  pen_ = CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_NONE);  // Win10 1809+
  return touch_ != nullptr || pen_ != nullptr;
}

POINT InputInjector::map(float nx, float ny) const {
  nx = std::clamp(nx, 0.f, 1.f);
  ny = std::clamp(ny, 0.f, 1.f);
  RECT rect;
  {
    std::lock_guard<std::mutex> lock(targetMu_);
    rect = target_;
  }
  LONG w = std::max<LONG>(1, rect.right - rect.left);
  LONG h = std::max<LONG>(1, rect.bottom - rect.top);
  return {rect.left + (LONG)(nx * (w - 1)), rect.top + (LONG)(ny * (h - 1))};
}

void InputInjector::handle(const proto::TouchEvent* ev, int n) {
  for (int i = 0; i < n; ++i) {
    if (ev[i].tool == proto::FINGER) injectTouch(ev[i]);
    else if (ev[i].tool == proto::MOUSE) injectMouse(ev[i]);
    else injectPen(ev[i]);
  }
}

void InputInjector::injectMouse(const proto::TouchEvent& e) {
  POINT p = map(e.x, e.y);
  int virtualX = GetSystemMetrics(SM_XVIRTUALSCREEN);
  int virtualY = GetSystemMetrics(SM_YVIRTUALSCREEN);
  int virtualWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  int virtualHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (virtualWidth <= 1 || virtualHeight <= 1) return;

  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi.dx = (LONG)((p.x - virtualX) * 65535.0 / (virtualWidth - 1));
  input.mi.dy = (LONG)((p.y - virtualY) * 65535.0 / (virtualHeight - 1));
  input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  const bool right = (e.buttons & 2) != 0;
  if (e.action == proto::DOWN && !right && !mouseLeftDown_) {
    input.mi.dwFlags |= MOUSEEVENTF_LEFTDOWN;
    mouseLeftDown_ = true;
  } else if (e.action == proto::DOWN && right && !mouseRightDown_) {
    input.mi.dwFlags |= MOUSEEVENTF_RIGHTDOWN;
    mouseRightDown_ = true;
  } else if (e.action == proto::UP || e.action == proto::CANCEL) {
    // Android reports no buttons on release, so release whatever is held.
    if (mouseLeftDown_) input.mi.dwFlags |= MOUSEEVENTF_LEFTUP;
    if (mouseRightDown_) input.mi.dwFlags |= MOUSEEVENTF_RIGHTUP;
    mouseLeftDown_ = mouseRightDown_ = false;
  }
  SendInput(1, &input, sizeof(input));
}

void InputInjector::scroll(float x, float y, float cursorX, float cursorY) {
  POINT p = map(cursorX, cursorY);
  int virtualX = GetSystemMetrics(SM_XVIRTUALSCREEN);
  int virtualY = GetSystemMetrics(SM_YVIRTUALSCREEN);
  int virtualWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  int virtualHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (virtualWidth <= 1 || virtualHeight <= 1) return;
  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi.dx = (LONG)((p.x - virtualX) * 65535.0 / (virtualWidth - 1));
  input.mi.dy = (LONG)((p.y - virtualY) * 65535.0 / (virtualHeight - 1));
  input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  SendInput(1, &input, sizeof(input));
  if (y != 0) {
    input = {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = (DWORD)(LONG)(y * WHEEL_DELTA);
    SendInput(1, &input, sizeof(input));
  }
  if (x != 0) {
    input = {};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_HWHEEL;
    input.mi.mouseData = (DWORD)(LONG)(x * WHEEL_DELTA);
    SendInput(1, &input, sizeof(input));
  }
}

// Keys that need the extended flag, or Windows treats them as numeric-keypad keys.
static bool isExtendedKey(uint16_t vk) {
  return (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE ||
      vk == VK_LWIN || vk == VK_RWIN;
}

void InputInjector::key(uint8_t kind, uint16_t code, bool down) {
  // Unicode input never triggers shortcuts, so send a real key while Ctrl/Alt/Win is held.
  if (kind == proto::UNICODE_KEY &&
      (downKeys_.count(VK_CONTROL) || downKeys_.count(VK_MENU) || downKeys_.count(VK_LWIN))) {
    const SHORT scan = VkKeyScanW(static_cast<WCHAR>(code));
    if (scan != -1) {
      kind = proto::VIRTUAL_KEY;
      code = LOBYTE(scan);
    }
  }
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  if (kind == proto::UNICODE_KEY) {
    input.ki.wScan = code;
    input.ki.dwFlags = KEYEVENTF_UNICODE | (down ? 0 : KEYEVENTF_KEYUP);
  } else {
    input.ki.wVk = code;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    if (isExtendedKey(code)) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (down) downKeys_.insert(code);
    else downKeys_.erase(code);
  }
  SendInput(1, &input, sizeof(input));
}

void InputInjector::releaseAll() {
  while (!downKeys_.empty()) key(proto::VIRTUAL_KEY, *downKeys_.begin(), false);
  if (mouseLeftDown_ || mouseRightDown_) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    if (mouseLeftDown_) input.mi.dwFlags |= MOUSEEVENTF_LEFTUP;
    if (mouseRightDown_) input.mi.dwFlags |= MOUSEEVENTF_RIGHTUP;
    SendInput(1, &input, sizeof(input));
    mouseLeftDown_ = mouseRightDown_ = false;
  }
  if (!activeTouches_.empty()) {
    for (auto& [id, info] : activeTouches_) {
      info.pointerInfo.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;
    }
    std::vector<POINTER_TYPE_INFO> all;
    all.reserve(activeTouches_.size());
    for (const auto& [id, touch] : activeTouches_) {
      POINTER_TYPE_INFO pointer{};
      pointer.type = PT_TOUCH;
      pointer.touchInfo = touch;
      all.push_back(pointer);
    }
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
      return a.touchInfo.pointerInfo.pointerId < b.touchInfo.pointerInfo.pointerId;
    });
    if (touch_) InjectSyntheticPointerInput(touch_, all.data(), (UINT32)all.size());
    activeTouches_.clear();
  }
  if (pen_ && penInContact_) {
    lastPen_.penInfo.pointerInfo.pointerFlags = POINTER_FLAG_UP;
    InjectSyntheticPointerInput(pen_, &lastPen_, 1);
    penInContact_ = false;
  }
}

void InputInjector::injectTouch(const proto::TouchEvent& e) {
  if (!touch_) return;

  auto active = activeTouches_.find(e.id);
  UINT32 pointerId = 0;
  if (e.action == proto::DOWN) {
    if (active != activeTouches_.end()) {
      pointerId = active->second.pointerInfo.pointerId;
    } else {
      for (pointerId = 1; pointerId <= kMaxTouchPointers; ++pointerId) {
        bool used = false;
        for (const auto& [id, touch] : activeTouches_)
          used |= touch.pointerInfo.pointerId == pointerId;
        if (!used) break;
      }
      if (pointerId > kMaxTouchPointers) return;
    }
  } else {
    if (active == activeTouches_.end()) return;
    pointerId = active->second.pointerInfo.pointerId;
  }

  POINT p = map(e.x, e.y);
  POINTER_TOUCH_INFO info{};
  info.pointerInfo.pointerType = PT_TOUCH;
  info.pointerInfo.pointerId = pointerId;
  info.pointerInfo.ptPixelLocation = p;
  info.touchFlags = TOUCH_FLAG_NONE;
  info.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_ORIENTATION | TOUCH_MASK_PRESSURE;
  info.orientation = 90;
  info.pressure = (UINT32)(std::clamp(e.pressure, 0.f, 1.f) * 1024);
  info.rcContact = {p.x - 2, p.y - 2, p.x + 2, p.y + 2};

  switch (e.action) {
    case proto::DOWN:
      info.pointerInfo.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
      activeTouches_[e.id] = info;
      break;
    case proto::MOVE:
      info.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
      activeTouches_[e.id] = info;
      break;
    default:  // UP / CANCEL
      info.pointerInfo.pointerFlags = POINTER_FLAG_UP;
      if (e.action == proto::CANCEL) info.pointerInfo.pointerFlags |= POINTER_FLAG_CANCELED;
      activeTouches_[e.id] = info;
      break;
  }
  std::vector<POINTER_TYPE_INFO> all;
  all.reserve(activeTouches_.size());
  for (auto& [id, touch] : activeTouches_) {
    if (id != e.id)
      touch.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
    POINTER_TYPE_INFO pointer{};
    pointer.type = PT_TOUCH;
    pointer.touchInfo = touch;
    all.push_back(pointer);
  }
  std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
    return a.touchInfo.pointerInfo.pointerId < b.touchInfo.pointerInfo.pointerId;
  });
  InjectSyntheticPointerInput(touch_, all.data(), (UINT32)all.size());
  if (e.action == proto::UP || e.action == proto::CANCEL) activeTouches_.erase(e.id);
}

void InputInjector::injectPen(const proto::TouchEvent& e) {
  if (!pen_) { injectTouch(e); return; }  // old Windows: fall back to touch
  POINT p = map(e.x, e.y);
  POINTER_TYPE_INFO ti{};
  ti.type = PT_PEN;
  auto& pi = ti.penInfo;
  pi.pointerInfo.pointerType = PT_PEN;
  pi.pointerInfo.pointerId = 1;
  pi.pointerInfo.ptPixelLocation = p;
  pi.penMask = PEN_MASK_PRESSURE;
  pi.pressure = (UINT32)(std::clamp(e.pressure, 0.f, 1.f) * 1024);
  pi.penMask |= PEN_MASK_TILT_X | PEN_MASK_TILT_Y;
  pi.tiltX = (LONG)std::clamp(e.tilt_x, -90.f, 90.f);
  pi.tiltY = (LONG)std::clamp(e.tilt_y, -90.f, 90.f);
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
  lastPen_ = ti;
  penInContact_ = e.action == proto::DOWN || e.action == proto::MOVE;
}
