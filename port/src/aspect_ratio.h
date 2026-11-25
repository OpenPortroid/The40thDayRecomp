// aspect_ratio.h - The game renders at the window's aspect ratio (ao2_aspect_ratio).
#pragma once

#include <array>
#include <cstdint>

#include <rex/ppc.h>

namespace ao2::aspect
{
  // The window whose client area "auto" follows (call before the game creates its device).
  void SetWindow(void *native_window_handle);
  // The active frame size within the console's 1280x720 back buffer.
  uint32_t GuestWidth();
  uint32_t GuestHeight();

  // Game thread. Lockstep enters through the console-size viewport, while
  // the RHI viewport and frame dimensions above stay at the local size.
  void UpdateSimulationViewport(uint8_t *base);
  void Tick(PPCContext &ctx, uint8_t *base);

  enum class ViewportUse { Simulation, Render };
  class ScopedViewport
  {
  public:
    ScopedViewport(uint8_t *base, ViewportUse use);
    ~ScopedViewport();
    ScopedViewport(const ScopedViewport &) = delete;
    ScopedViewport &operator=(const ScopedViewport &) = delete;

  private:
    uint8_t *base_;
    uint32_t viewport_ = 0;
    std::array<uint32_t, 5> saved_{};
  };
} // namespace ao2::aspect
