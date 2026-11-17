// (AO2PlayerController::ApplyWeaponRecoil, sub_82454A80: controller+3184,
// +3208 (ComputeAndApplyHitRecoil). UpdateLookingAction (sub_82467AC0, f1 =
  constexpr float kWeaponDeceleration = 50000.0f; // [0x82022DDC]
  constexpr float kStopSpeed = 0.1f;              // [0x820014F4]

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(ao2::guest::LoadU32(base, addr));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    ao2::guest::StoreU32(base, addr, std::bit_cast<uint32_t>(f));
  }

