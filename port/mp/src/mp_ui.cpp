#include <cstring>
#include <rex/cvar.h>
#include "mp_ui.h"
#include <cstring>
#include "action_keys.h"
#include "aspect_ratio.h"
#include "shooter_keys.h"
#include "game_language.h"
#include "keyboard_prompts.h"
#include "perf_host.h"
#include "ui_theme.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <rex/logging.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/windowed_app_context.h>
#include <vector>
#include <windows.h>

#include "menu_settings.h"

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;


using Mouse = rex::ui::MouseEvent;
rex::ui::Window *window;
// Center the guest frame in the host window. Scaleform fills this frame
// with its 1280x720 stage, cropping the edges on other aspect ratios.
struct View {
  float scale, left, top;
  View(float w, float h)
      : scale(std::max(.001f, std::min(w / ao2::aspect::GuestWidth(), h / ao2::aspect::GuestHeight()))),
        left((w - 1280 * scale) / 2), top((h - 720 * scale) / 2) {}
};
void MouseLook(bool active) {
  using Fn = void (*)(uint32_t);
  static auto set = reinterpret_cast<Fn>(GetProcAddress(
      GetModuleHandleW(L"rexruntime.dll"), "rex_input_set_mouse_look"));
  if (set)
    set(active);
}
struct Row {
  float x, y, alpha;
  unsigned vertices;
};
std::vector<Row> frame, rows;
std::mutex lock;
std::atomic<bool> visible{};
int target = -1, selected = -1;
bool confirm{};
uint16_t pending{};
Clock::time_point deadline{}, next{}, release{}, lastMenu{};
uint16_t held = 0;

int lastStep = -1;
constexpr uint16_t up = 1, down = 2, accept = 0x1000, back = 0x2000;
bool Main() {
  return rows.size() == 8 && rows[0].vertices == 60 && rows[5].vertices == 42;
}

void Cancel() {
  target = lastStep = -1;
  held = pending = 0;
  confirm = false;
}

bool optionsActive = false;
int cursorX = -1, cursorY = -1;
bool moved = false, clicked = false;
int wheel = 0;

class Listener : public rex::ui::WindowInputListener {
  bool Ready() { return visible && window->HasFocus() && !ao2::menu::IsOpen(); }
  void Point(Mouse &e, bool click) {
    if (!Ready())
      return;
    std::lock_guard guard(lock);
    View view(window->GetActualPhysicalWidth(),
              window->GetActualPhysicalHeight());
    const float x = (e.x() - view.left) / view.scale;
    const float y = (e.y() - view.top) / view.scale;
    if (optionsActive) {
      cursorX = int(x);
      cursorY = int(y);
      moved = true;
      clicked |= click;
      return;
    }
    if (!click && (confirm || pending))
      return;
    if (Main() && click && y >= 580 && y <= 630) {
      Cancel();
      if (x >= 165 && x < 310)
        pending = accept;
      else if (x >= 390 && x < 630)
        pending = 0x4000;
      else if (x >= 655 && x < 930)
        pending = 0x8000;
      else if (x >= 945 && x < 1100)
        pending = back;
      deadline = Clock::now() + 300ms;
      return;
    }
    for (int i = 0; i < int(rows.size()); ++i) {
      auto &r = rows[i];
      if (x >= r.x - 25 && x <= r.x + std::max(175.f, r.vertices * 3.2f) &&
          y >= r.y + 2 && y < r.y + 35) {
        if (target != i) lastStep = -1;
        target = i;
        confirm = click;
        deadline = Clock::now() + 1800ms;
        return;
      }
    }
    Cancel();
  }
  void Press(uint16_t button) {
    std::lock_guard guard(lock);
    Cancel();
    pending = button;
    deadline = Clock::now() + 300ms;
  }
  void OnMouseMove(Mouse &e) override { Point(e, false); }
  void OnMouseDown(Mouse &e) override {
    if (!Ready())
      return;
    if (e.button() == Mouse::Button::kLeft)
      Point(e, true);
    else if (e.button() == Mouse::Button::kRight)
      Press(back);
    else
      return;
    e.set_handled(true);
  }
  void OnMouseWheel(Mouse &e) override {
    if (!Ready() || !e.scroll_y())
      return;
    {
      std::lock_guard guard(lock);
      if (optionsActive) {
        wheel = e.scroll_y() > 0 ? 1 : -1;
        e.set_handled(true);
        return;
      }
    }
    Press(e.scroll_y() > 0 ? up : down);
    e.set_handled(true);
  }
  void OnKeyDown(rex::ui::KeyEvent &e) override {
    if (Ready() && int(e.virtual_key()) == 27 && !e.prev_state()) {
      Press(back);
      e.set_handled(true);
    }
  }
} listener;
} // namespace

namespace mp_ui {
void Toggle() {}
} // namespace mp_ui
namespace mp_ui {
void Attach(rex::ui::Window *w) {
  window = w;
  window->AddInputListener(&listener, 40);
}
bool MenuVisible() { return visible; }
void Label(float x, float y, float alpha, unsigned vertices) {
  if (frame.size() < 96 && x > -1 && x < .8f && y > -.85f && y < .9f &&
      alpha > .45f && vertices >= 6)
    frame.push_back({640 + .5f * ao2::aspect::GuestWidth() * x,
                     360 - .5f * ao2::aspect::GuestHeight() * y, alpha, vertices});
}
void EndFrame() {
  std::lock_guard guard(lock);
  rows.clear();
  std::sort(frame.begin(), frame.end(),
            [](auto &a, auto &b) { return a.x < b.x; });
  for (auto begin = frame.begin(); begin != frame.end();) {
    auto end = std::find_if(begin, frame.end(),
                            [&](auto &r) { return r.x - begin->x >= 4; });
    if (size_t(end - begin) > rows.size())
      rows.assign(begin, end);
    begin = end;
  }
  frame.clear();
  std::sort(rows.begin(), rows.end(),
            [](auto &a, auto &b) { return a.y < b.y; });
  selected = -1;
  for (int i = 0; i < int(rows.size()); ++i)
    if (rows[i].alpha > .86f) {
      if (selected >= 0) {
        selected = -1;
        break;
      }
      selected = i;
    }
  bool now = rows.size() >= 2 && rows.size() <= 20 && selected >= 0;
  if (now)
    lastMenu = Clock::now();
  // Highlight transitions briefly draw two bright rows. Keep the cursor
  // free during that animation, but wait for one selection before accepting.
  bool menu = optionsActive || now || Clock::now() - lastMenu < 250ms;
  if (visible.exchange(menu) != menu && menu)
    REXLOG_INFO("MP menu: {} rows, selected {}, main {}", rows.size(), selected,
                Main());
  MouseLook(!menu);
  if (!menu || target >= int(rows.size()) || Clock::now() > deadline)
    Cancel();
}
} // namespace mp_ui

extern "C" REX_FUNC(__imp__mp_sub_825AAC98);
extern "C" REX_FUNC(mp_sub_825AAC98) {
  const auto user = ctx.r3.u32, state = ctx.r4.u32;
  __imp__mp_sub_825AAC98(ctx, base);
  if (!user && state && !ctx.r3.u32 && visible) {
    static std::once_flag seen;
    std::call_once(seen, [&] {
      REXLOG_INFO("MP menu: player one input poll at {:08X}", uint32_t(ctx.lr));
    });
  }
  if (!user && !ctx.r3.u32 && state && window && !ao2::menu::IsOpen() &&
      rex::cvar::Query<bool>("mnk_mode")) {
    auto *p = base + state;
    ao2::shooterkeys::Apply(p);
    auto extra = ao2::actionkeys::CombinedActionButtons();
    if (!visible && window->HasFocus()) {
      p[4] |= uint8_t(extra >> 8);
      p[5] |= uint8_t(extra);
    }
  }
  if (user || ctx.r3.u32 || !state || !visible || !window ||
      !window->HasFocus() || ao2::menu::IsOpen())
    return;
  std::unique_lock guard(lock);
  const auto now = Clock::now();
  auto *pad = base + state;
  if ((pad[5] & 16) && ao2::prompts::KeyboardInputActive()) {
    pad[5] &= ~16;
    pad[4] |= 0x20;
  }
  // Only the viewport poll may call into ActionScript.
  if (uint32_t(ctx.lr) == 0x82F910B4) {
    if (optionsActive && pending == back) {
      pad[4] |= 0x20;
      Cancel();
    }
    bool active = optionsActive;
    const int x = moved ? cursorX : -1, y = moved ? cursorY : -1, scroll = wheel;
    const bool click = clicked;
    moved = clicked = false;
    wheel = 0;
    // GFx and resolution changes can wait for the renderer, which also takes lock.
    guard.unlock();
    const bool consumed = ao2::menusettings::VersusPoll(ctx, base, pad, x, y, click, scroll, active);
    guard.lock();
    optionsActive = active;
    if (consumed) {
      Cancel();
      return;
    }
  }
  if (now < release && held) {
    pad[4] |= uint8_t(held >> 8);
    pad[5] |= uint8_t(held);
    return;
  }
  if (now < next || now > deadline || selected < 0)
    return;
  if (pad[4] || pad[5]) {
    Cancel();
    return;
  }
  uint16_t button = pending;
  if (target >= 0 && target != selected) {
    if (uint32_t(ctx.lr) != 0x82F910B4)
      return;
    static Clock::time_point retry;
    if (lastStep != selected) {
      lastStep = selected;
      retry = now + 150ms;
      const int steps = target - selected;
      // TU3 viewport poll keeps its viewport in r28 across XInputGetState.
      // Dispatch all transitions now. Confirm only after the highlight matches.
      guard.unlock();
      ao2::actionkeys::MoveVersusMenu(ctx, base, ctx.r28.u32, steps);
      return;
    }
    // Some screens only process pad state. Fall back if focus never moved.
    if (now < retry) return;
    retry = now + 150ms;
    button = target > selected ? down : up;
  } else {
    if (target >= 0 && confirm)
      button = accept;
    Cancel();
  }
  if (!button)
    return;
  pad[4] = uint8_t(button >> 8);
  pad[5] = uint8_t(button);
  pad[6] = pad[7] = 0;
  ++pad[3];
  held = button;
  release = now + 42ms;
  next = now + 110ms;
}
