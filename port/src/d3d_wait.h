// d3d_wait.h - The game's D3D waits for the GPU sleep (d3d_wait.cpp).
#pragma once

namespace ao2::gpu
{
  // Called by the GPU command thread after it wrote something the guest's
  // D3D may be waiting for (a fence, the ring's read pointer, an interrupt).
  void NotifyGuestProgress();
} // namespace ao2::gpu
