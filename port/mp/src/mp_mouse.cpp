#include "mp_mouse.h"
#include "mp_ui.h"
#include "perf_host.h"
#include "scene_view.h"
#include <atomic>
#include <cmath>
#include "guest_call.h"
#include <rex/cvar.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/ui_event.h>
#include <chrono>
#include <mutex>
#include <utility>

REXCVAR_DECLARE(double, ao2_mouse_sensitivity);
REXCVAR_DECLARE(bool, ao2_mouse_invert_y);
REXCVAR_DECLARE(bool, ao2_mouse_aim);
REXCVAR_DECLARE(double, ao2_mouse_zoom_sensitivity);

static std::atomic<float> cameraFov{70.f};

void VersusViewFov(PPCRegister &f30) {
  cameraFov.store(float(f30.f64), std::memory_order_relaxed);
  f30.f64 = ao2::camera::VersusFov(f30.f64);
}

namespace {
using Clock = std::chrono::steady_clock;
std::atomic<uint32_t> localController{};
std::mutex motion;
float dx{}, dy{};
Clock::time_point lastUpdate{};
rex::ui::Window *gameWindow{};
class Listener : public rex::ui::WindowInputListener {
  void OnMouseMove(rex::ui::MouseEvent &e) override {
    if (!REXCVAR_GET(ao2_mouse_aim) || mp_ui::MenuVisible() || ao2::menu::IsOpen() ||
        !gameWindow->HasFocus() || gameWindow->GetCursorVisibility() != rex::ui::Window::CursorVisibility::kHidden)
      return;
    std::lock_guard lock(motion);
    if (Clock::now() - lastUpdate < std::chrono::milliseconds(250)) {
      dx += e.dx();
      dy += e.dy();
    }
  }
} listener;
}
bool mp_mouse::Looking() {
  std::lock_guard lock(motion);
  return Clock::now() - lastUpdate < std::chrono::milliseconds(500);
}
uint32_t mp_mouse::LocalController() { return localController.load(std::memory_order_relaxed); }
void mp_mouse::SetLocalController(uint32_t controller) {
  if (localController.exchange(controller, std::memory_order_relaxed) != controller) {
    std::lock_guard lock(motion);
    dx = dy = 0;
    lastUpdate = {};
  }
}

void mp_mouse::Attach(rex::ui::Window *window) {
  gameWindow = window;
  rex::cvar::SetFlagByName("mnk_mouse_to_stick", REXCVAR_GET(ao2_mouse_aim) ? "false" : "true");
  window->AddInputListener(&listener, 32);
}

extern "C" REX_FUNC(__imp__mp_sub_82EA9128);
extern "C" REX_FUNC(mp_sub_82EA9128) {
  // TU3 AO3MPPlayerController.UpdateLookingAction loads the pawn at +1552
  // and copies its float look rotator (+4104) before applying stick rotation.
  // Other players must never consume this window's motion.
  if (!gameWindow || ctx.r3.u32 != localController.load(std::memory_order_relaxed)) {
    __imp__mp_sub_82EA9128(ctx, base);
    return;
  }
  auto pawn = ao2::guest::LoadU32(base, ctx.r3.u32 + 1552);
  float x, y;
  {
    std::lock_guard lock(motion);
    x = std::exchange(dx, 0.f);
    y = std::exchange(dy, 0.f);
    lastUpdate = Clock::now();
  }
  if (pawn && (x || y) && gameWindow->HasFocus() &&
      !mp_ui::MenuVisible() && !ao2::menu::IsOpen() && REXCVAR_GET(ao2_mouse_aim)) {
    const float fov = cameraFov.load(std::memory_order_relaxed);
    constexpr double halfDegree = 3.14159265358979323846 / 360.0;
    const double zoom = fov > 1 && fov < 69.9f
        ? std::tan(fov * halfDegree) / std::tan(70 * halfDegree) * REXCVAR_GET(ao2_mouse_zoom_sensitivity)
        : 1.0;
    const float units = float(zoom * 0.022 * (65536.0 / 360.0) * REXCVAR_GET(ao2_mouse_sensitivity));
    auto turn = [&](uint32_t addr, float delta) {
      float angle = std::bit_cast<float>(ao2::guest::LoadU32(base, addr));
      ao2::guest::StoreU32(base, addr, std::bit_cast<uint32_t>(angle + delta * units));
    };
    turn(pawn + 4104, REXCVAR_GET(ao2_mouse_invert_y) ? y : -y);
    turn(pawn + 4108, x);
  }
  __imp__mp_sub_82EA9128(ctx, base);
}
