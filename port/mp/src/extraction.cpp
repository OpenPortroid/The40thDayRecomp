// TU3 MP menu data provider. sub_82E00CD8 registers IsExtractionLocked
// at +152 and IsExtractionRequested at +156. The boolean getter compares
// the interned key at *r4, writes a 32-bit result to *r5 and returns success.
// The original +152 branch defaults to locked without a session. Answer
// locally for every menu, including Quick Match, Private Match and Browse.
#include "guest_call.h"

extern "C" REX_FUNC(__imp__mp_sub_82E15D80);
extern "C" REX_FUNC(mp_sub_82E15D80)
{
  const auto provider = ctx.r3.u32;
  const auto key = ctx.r4.u32;
  const auto result = ctx.r5.u32;
  if (provider && key && result)
  {
    const auto locked = ao2::guest::LoadU32(base, provider + 152);
    if (locked && ao2::guest::LoadU32(base, locked) == ao2::guest::LoadU32(base, key))
    {
      ao2::guest::StoreU32(base, result, 0);
      ctx.r3.u64 = 1;
      return;
    }
  }
  __imp__mp_sub_82E15D80(ctx, base);
}
