// aspect_ratio.h - The game renders at the window's aspect ratio (ao2_aspect_ratio).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace ao2::aspect
{
  // The window whose client area "auto" follows (call before the game creates its device).
  void SetWindow(void *native_window_handle);
  // The guest back buffer size the game was given (1280x720 until the device exists or when unchanged).
  uint32_t GuestWidth();
  uint32_t GuestHeight();
  // Game thread, between frames: the live size follows ao2_aspect_ratio
  // (and the window, for "auto").
  void Tick(PPCContext &ctx, uint8_t *base);
} // namespace ao2::aspect
