// ApplyModifier (sub_82DB9438, vtable +308; r3 = modifier, r4 = camera
#include "decouple.h"

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(ao2::guest::LoadU32(base, addr));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    ao2::guest::StoreU32(base, addr, std::bit_cast<uint32_t>(f));
  }
extern "C" REX_FUNC(__imp__sub_82DB9438);
extern "C" REX_FUNC(sub_82DB9438)
  ao2::decouple::LogExtraDrawCall("camera shake", ctx, base);
    __imp__sub_82DB9438(ctx, base);
  __imp__sub_82DB9438(ctx, base);
