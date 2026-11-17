// guest_call.h - Calling the game's functions from the port's hooks.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#include <rex/ppc.h>
#include <rex/runtime.h>

namespace ao2::guest
{
  inline uint32_t LoadU32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::byteswap(v);
  }
  inline void StoreU32(uint8_t *base, uint32_t addr, uint32_t value)
  {
    value = std::byteswap(value);
    std::memcpy(base + addr, &value, 4);
  }

  // A stack for a callee below the hooked function's frame and its red zone;
  // scratch memory goes between top + 256 and top + 1000 (the callee's
  // parameter save area is right above its stack pointer).
  inline uint32_t ScratchStack(const PPCContext &ctx)
  {
    return (ctx.r1.u32 - 1024) & ~15u;
  }

  // Calls a guest function (r3..r7) on this thread; the context is restored
  // afterwards. The callee gets its own stack below `stack_top`.
  inline uint32_t Call(PPCContext &ctx, uint8_t *base, uint32_t fn, uint32_t stack_top, uint64_t r3, uint64_t r4 = 0,
                       uint64_t r5 = 0, uint64_t r6 = 0, uint64_t r7 = 0)
  {
    PPCContext saved = ctx;
    ctx.r1.u64 = stack_top;
    ctx.r3.u64 = r3;
    ctx.r4.u64 = r4;
    ctx.r5.u64 = r5;
    ctx.r6.u64 = r6;
    ctx.r7.u64 = r7;
    rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
    uint32_t result = ctx.r3.u32;
    ctx = saved;
    return result;
  }

  // The first local player (GEngine +820: the players array) and its
  // PlayerController (+64); 0 if none.
  constexpr uint32_t kEngine = 0x837B7DF4; // GEngine
  inline uint32_t LocalPlayer(const uint8_t *base)
  {
    uint32_t engine = LoadU32(base, kEngine);
    uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
    return players && int32_t(LoadU32(base, engine + 824)) > 0 ? LoadU32(base, players) : 0;
  }
  inline uint32_t LocalController(const uint8_t *base)
  {
    uint32_t player = LocalPlayer(base);
    return player ? LoadU32(base, player + 64) : 0;
  }
} // namespace ao2::guest
