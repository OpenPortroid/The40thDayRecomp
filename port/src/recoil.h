// recoil.h - Weapon and hit recoil at the console's rate (recoil.cpp).
#pragma once

#include <cstdint>

namespace ao2::recoil
{
  // Around AO2PlayerController::UpdateLookingAction (mouse_aim.cpp's hook of
  // sub_82467AC0; dt = its f1), game thread.
  void BeforeLook(uint8_t *base, uint32_t controller, double dt);
  void AfterLook(uint8_t *base, uint32_t controller);
} // namespace ao2::recoil
