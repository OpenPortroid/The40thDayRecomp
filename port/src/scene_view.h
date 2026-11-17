// scene_view.h - What the renderer needs to know of the game's view.
#pragma once

namespace ao2::camera
{
  // The horizontal field of view (degrees) of the last scene view made, as
  // drawn (after ao2_fov; interp_camera.cpp).
  float SceneFov();
} // namespace ao2::camera
