// movie_fade.cpp - The startup movies stay visible.
//
// The full-screen movie player (Bink; drawn by sub_82BEFB98) multiplies the
// picture by a fade value (sub_82BE91D8: from [+248] to [+252] over the
// double [+240] seconds since [+232]). When the game is done loading behind
// the startup movies it sends the player "stop, fading out over N seconds"
// (sub_82BF5DE8, r3 = command: +4 fade seconds, +12 player). While the
// playlist ([+152] current of [+144]) still has movies to go, the stop itself
// is only noted ([+156] = 1) - but the fade to 0 starts at once. The console
// loads for longer than the logos play; here loading takes a moment, so the
// logos played to the end fully transparent: a black screen with sound.
//
// The deferred stop now leaves the fade alone.
#include <bit>
#include <cstring>

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_movie_fade_fix, true, "Gameplay",
                    "Startup movies stay visible when the game finishes loading before they end");

namespace
{
  uint32_t Load32(const uint8_t *base, uint32_t address)
  {
    uint32_t v;
    std::memcpy(&v, base + address, 4);
    return std::byteswap(v);
  }
  void Store32(uint8_t *base, uint32_t address, uint32_t v)
  {
    v = std::byteswap(v);
    std::memcpy(base + address, &v, 4);
  }
} // namespace

extern "C" REX_FUNC(__imp__sub_82BF5DE8);
extern "C" REX_FUNC(sub_82BF5DE8)
{
  uint32_t command = ctx.r3.u32;
  if (REXCVAR_GET(ao2_movie_fade_fix) && command)
  {
    float fade = std::bit_cast<float>(Load32(base, command + 4));
    uint32_t player = Load32(base, command + 12);
    if (fade != 0.0f && player)
    {
      int32_t current = int32_t(Load32(base, player + 152));
      int32_t count = int32_t(Load32(base, player + 144));
      if (current != -1 && current < count - 1)
      {
        Store32(base, player + 156, 1); // stop once the playlist is through
        ctx.r3.u64 = 16;
        return;
      }
    }
  }
  __imp__sub_82BF5DE8(ctx, base);
}
