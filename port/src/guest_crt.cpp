// guest_crt.cpp - The game's memcpy and memset, native.
//
// The C runtime linked into the game has hand-written PowerPC memcpy
// (sub_832D9A90) and memset (sub_832DA0B0). Recompiled, every 8-byte word a
// memcpy moves goes through a byte swap on the load and another on the
// store, and memset stores word by word; ~1800 and ~1600 call sites, on
// every thread (the D3D runtime's shader setup, UE3's arrays, ...).
//
//   sub_832D9A90  memcpy(r3 = to, r4 = from, r5 = bytes): r3 stays `to`
//                 (kept at -8(r1) and reloaded). Copies forward; ranges that
//                 overlap get memmove here.
//   sub_832DA0B0  memset(r3 = to, r4 = byte, r5 = bytes): r3 untouched.
//
// Neither touches MMIO (the recompiled bodies use plain loads and stores).
// A range that crosses 0xE0000000 (the physical mapping is 4 KB further on
// the host) goes to the recompiled code.
//
// ao2_native_crt: false runs the recompiled code.
#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_native_crt, true, "Gameplay",
                    "The game's memcpy and memset run natively (false: the recompiled PowerPC code)");

namespace
{
  bool Enabled()
  {
    static const bool enabled = REXCVAR_GET(ao2_native_crt);
    return enabled;
  }

  uint8_t *Host(uint8_t *base, uint32_t address)
  {
    return base + address + (address >= 0xE0000000u ? 0x1000u : 0u);
  }

  // The range [address, address + bytes) stays on one side of 0xE0000000
  // and does not wrap.
  bool OneMapping(uint32_t address, uint32_t bytes)
  {
    uint64_t end = uint64_t(address) + bytes;
    if (end > 0x100000000ull)
    {
      return false;
    }
    return address >= 0xE0000000u || end <= 0xE0000000ull;
  }
} // namespace

extern "C" REX_FUNC(__imp__sub_832D9A90);
extern "C" REX_FUNC(sub_832D9A90)
{
  uint32_t to = ctx.r3.u32, from = ctx.r4.u32, bytes = ctx.r5.u32;
  if (!Enabled() || !OneMapping(to, bytes) || !OneMapping(from, bytes))
  {
    __imp__sub_832D9A90(ctx, base);
    return;
  }
  if (bytes)
  {
    std::memmove(Host(base, to), Host(base, from), bytes);
  }
  // std r3,-8(r1): the return value's slot below the stack pointer.
  uint64_t saved = __builtin_bswap64(ctx.r3.u64);
  std::memcpy(base + uint32_t(ctx.r1.u32 - 8), &saved, 8);
}

extern "C" REX_FUNC(__imp__sub_832DA0B0);
extern "C" REX_FUNC(sub_832DA0B0)
{
  uint32_t to = ctx.r3.u32, bytes = ctx.r5.u32;
  if (!Enabled() || !OneMapping(to, bytes))
  {
    __imp__sub_832DA0B0(ctx, base);
    return;
  }
  if (bytes)
  {
    std::memset(Host(base, to), ctx.r4.u8, bytes);
  }
}
