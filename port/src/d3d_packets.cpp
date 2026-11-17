// d3d_packets.cpp - The game's D3D register packet writers, native.
//
// When a draw commits its state, the Xbox 360 D3D library (linked into the
// game) writes the registers marked dirty into the command buffer as PM4
// type-0 packets: a 64-bit mask, one bit per register or group of
// registers, is walked run by run (count leading zeros of the mask, then of
// its complement) and every run becomes a header ((count - 1) << 16 |
// register) and the values. Four writers, all called by the commit (sub_82EBE430
// and its siblings) on the rendering thread:
//
//   sub_82EC4918  any registers, one dword per bit (r5 = first register, r6 = values)
//   sub_82EC4CB0  shader float constants, 16 dwords per bit, the values
//                 16-byte aligned (type-2 NOPs before the header)
//   sub_82EC49D8  16 bytes per bit from device +10272 (registers 9096...),
//                 after a fixed preamble
//   sub_82EC4B58  fetch constants, 6 dwords per bit from device +1152
//                 (registers 0x4800...), 8-byte aligned, then a closing packet
//
// Device: +48 the write pointer (the last dword written), +52 the end of
// the space, +56 the end before a preamble needs sub_82EC0278 (which makes
// room and returns the new write pointer). A run that does not fit goes to
// sub_82EC42D0 (it writes what fits, kicks the buffer and the rest) as in
// the original.
//
// Recompiled, every value copied went through a byte swap on the load and
// one on the store (lvx128 / stvx128, ld / std); the values are copied here
// as the guest's bytes. The writers took ~3% of the rendering thread.
//
// The indexed draw that calls them (sub_82EBE430) is native too: it hands
// the dirty masks to the writers and writes the draw packets; the shader
// setup it calls (sub_82EC5AD8: hundreds of branches, ~1% of the thread
// spread over them) stays recompiled.
//
// ao2_d3d_native_packets: on, off (the recompiled code), verify (both on the
// same state, the bytes compared; mismatches to d3d_packets.log and
// d3d_draw.log).
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "log_files.h"

REXCVAR_DEFINE_STRING(ao2_d3d_native_packets, "on", "Gameplay",
                      "The game's D3D register packet writers: on (native), off (recompiled), verify (both, "
                      "compared, mismatches to d3d_packets.log)")
    .allowed({"on", "off", "verify"});

extern "C" REX_FUNC(sub_82EC42D0);
extern "C" REX_FUNC(sub_82EC0278);

namespace
{
  constexpr uint32_t kWrite = 48, kEnd = 52, kPreambleEnd = 56;
  constexpr uint32_t kNop = 0x80000000; // PM4 type 2

  uint8_t *Host(uint8_t *base, uint32_t address)
  {
    return base + address + (address >= 0xE0000000u ? 0x1000u : 0u);
  }
  uint32_t Ld(uint8_t *base, uint32_t address)
  {
    uint32_t v;
    std::memcpy(&v, Host(base, address), 4);
    return std::byteswap(v);
  }
  void St(uint8_t *base, uint32_t address, uint32_t value)
  {
    value = std::byteswap(value);
    std::memcpy(Host(base, address), &value, 4);
  }
  void Copy(uint8_t *base, uint32_t to, uint32_t from, uint32_t bytes)
  {
    std::memcpy(Host(base, to), Host(base, from), bytes);
  }

  // PowerPC sld / cntlzd: shifts of 64 or more give 0, cntlzd(0) is 64.
  uint64_t Shl(uint64_t v, uint32_t n)
  {
    return n >= 64 ? 0 : v << n;
  }
  uint32_t Clz(uint64_t v)
  {
    return uint32_t(std::countl_zero(v));
  }
  uint32_t Header(uint32_t count, uint32_t reg)
  {
    return ((count - 1) << 16) | reg;
  }

  // sub_82EC42D0(device, write pointer, register, values - 4, count, per bit): the write pointer after.
  uint32_t WriteSplit(PPCContext &ctx, uint8_t *base, uint32_t dev, uint32_t p, uint32_t reg, uint32_t src,
                      uint32_t count, uint32_t per_bit)
  {
    ctx.r3.u64 = dev;
    ctx.r4.u64 = p;
    ctx.r5.u64 = reg;
    ctx.r6.u64 = src;
    ctx.r7.u64 = count;
    ctx.r8.u64 = per_bit;
    sub_82EC42D0(ctx, base);
    return ctx.r3.u32;
  }
  uint32_t MakeRoom(PPCContext &ctx, uint8_t *base, uint32_t dev)
  {
    ctx.r3.u64 = dev;
    sub_82EC0278(ctx, base);
    return ctx.r3.u32;
  }

  // Writes 8-byte aligned: a NOP that the header overwrites when the pointer already is.
  uint32_t Align8(uint8_t *base, uint32_t p)
  {
    St(base, p + 4, kNop);
    return p + (p & 7);
  }

  // sub_82EC4918
  void Registers(PPCContext &ctx, uint8_t *base)
  {
    uint32_t dev = ctx.r3.u32, reg = ctx.r5.u32, src = ctx.r6.u32 - 4;
    uint64_t mask = ctx.r4.u64;
    uint32_t p = Ld(base, dev + kWrite);
    do
    {
      uint32_t lz = Clz(mask);
      mask = Shl(mask, lz);
      src += lz * 4;
      uint32_t r = lz + reg;
      uint32_t n = Clz(~mask);
      if (p + n * 4 >= Ld(base, dev + kEnd))
      {
        p = WriteSplit(ctx, base, dev, p, r, src, n, 1);
      }
      else
      {
        St(base, p + 4, Header(n, r));
        Copy(base, p + 8, src + 4, n * 4);
        p += 4 + n * 4;
      }
      src += n * 4;
      reg = n + r;
      mask = Shl(mask, n);
    } while (mask);
    St(base, dev + kWrite, p);
  }

  // sub_82EC4CB0
  void FloatConstants(PPCContext &ctx, uint8_t *base)
  {
    uint32_t dev = ctx.r3.u32, reg = ctx.r5.u32, src = ctx.r6.u32 - 4;
    uint64_t mask = ctx.r4.u64;
    uint32_t p = Ld(base, dev + kWrite);
    do
    {
      uint32_t lz = Clz(mask);
      mask = Shl(mask, lz);
      src += lz * 64;
      uint32_t r = lz * 16 + reg;
      uint32_t n = Clz(~mask);
      uint32_t count = n * 16;
      if ((count + 3) * 4 + p >= Ld(base, dev + kEnd))
      {
        p = WriteSplit(ctx, base, dev, p, r, src, count, 16);
        src += count * 4;
      }
      else
      {
        // The values start 16-byte aligned: the header lands at 8 mod 16.
        static constexpr uint32_t kNops[4] = {2, 1, 0, 3};
        for (uint32_t i = kNops[(p & 15) / 4]; i; --i)
        {
          St(base, p + 4, kNop);
          p += 4;
        }
        St(base, p + 4, Header(count, r));
        p += 4;
        if (((src + 4) & 15) == 0)
        {
          // The values are aligned (as they always are): one copy.
          Copy(base, p + 4, src + 4, n * 64);
          src += n * 64;
          p += n * 64;
        }
        else
        {
          for (uint32_t i = 0; i < n; ++i)
          {
            // lvx128 / stvx128: 16-byte aligned addresses.
            for (uint32_t v = 0; v < 64; v += 16)
            {
              Copy(base, (p + 4 + v) & ~15u, (src + 4 + v) & ~15u, 16);
            }
            src += 64;
            p += 64;
          }
        }
      }
      reg = count + r;
      mask = Shl(mask, n);
    } while (mask);
    St(base, dev + kWrite, p);
  }

  // sub_82EC49D8
  void Preamble16(PPCContext &ctx, uint8_t *base)
  {
    uint32_t dev = ctx.r3.u32;
    uint64_t mask = ctx.r4.u64;
    uint32_t p = Ld(base, dev + kWrite);
    if (p > Ld(base, dev + kPreambleEnd))
    {
      p = MakeRoom(ctx, base, dev);
    }
    const uint32_t preamble[] = {0x2007, Ld(base, dev + 10396), 0xA31, 0x10000, 0x10A2F, 0, 0x1000,
                                 0xC0043C00, 3, 0xA31, 0, kNop, 8};
    for (uint32_t v : preamble)
    {
      St(base, p + 4, v);
      p += 4;
    }
    St(base, dev + kWrite, p);
    uint32_t reg = 9096, src = dev + 10272 - 4;
    do
    {
      uint32_t lz = Clz(mask);
      mask = Shl(mask, lz);
      src += lz * 16;
      reg += lz * 4;
      uint32_t n = Clz(~mask);
      uint32_t bytes = n * 16, count = n * 4;
      if (bytes + p + 4 >= Ld(base, dev + kEnd))
      {
        p = WriteSplit(ctx, base, dev, p, reg, src, count, 4);
      }
      else
      {
        p = Align8(base, p);
        St(base, p + 4, Header(count, reg));
        Copy(base, p + 8, src + 4, bytes);
        p += 4 + bytes;
      }
      src += bytes;
      reg += count;
      mask = Shl(mask, n);
    } while (mask);
    St(base, dev + kWrite, p);
  }

  // sub_82EC4B58
  void FetchConstants(PPCContext &ctx, uint8_t *base)
  {
    uint32_t dev = ctx.r3.u32;
    uint64_t mask = ctx.r4.u64;
    uint32_t p = Ld(base, dev + kWrite);
    uint32_t reg = 0x4800, src = dev + 1152 - 4;
    bool split = false;
    do
    {
      uint32_t lz = Clz(mask);
      mask = Shl(mask, lz);
      uint32_t r = lz * 6 + reg;
      src += lz * 24;
      uint32_t n = Clz(~mask);
      uint32_t count = n * 6;
      split = (count + 5) * 4 + p >= Ld(base, dev + kEnd);
      if (split)
      {
        p = WriteSplit(ctx, base, dev, p, r, src, count, 6);
        src += count * 4;
      }
      else
      {
        p = Align8(base, p);
        St(base, p + 4, Header(count, r));
        Copy(base, p + 8, src + 4, n * 24);
        src += n * 24;
        p += 4 + n * 24;
      }
      reg = count + r;
      mask = Shl(mask, n);
    } while (mask);
    // The closing packet, written differently after a split run.
    if (split)
    {
      St(base, dev + kWrite, p);
      if (p > Ld(base, dev + kPreambleEnd))
      {
        p = MakeRoom(ctx, base, dev);
      }
      for (uint32_t v : {0x25000u, 0u, 0u, 0u})
      {
        St(base, p + 4, v);
        p += 4;
      }
    }
    else
    {
      for (uint32_t v : {0x25000u, 0u, 0x25000u, 0u})
      {
        St(base, p + 4, v);
        p += 4;
      }
    }
    St(base, dev + kWrite, p);
  }

  enum class Mode
  {
    kOn,
    kOff,
    kVerify
  };
  Mode GetMode()
  {
    static const Mode mode = [] {
      std::string v = REXCVAR_GET(ao2_d3d_native_packets);
      return v == "off" ? Mode::kOff : v == "verify" ? Mode::kVerify : Mode::kOn;
    }();
    return mode;
  }

  struct VerifyStats
  {
    uint64_t compared = 0, skipped = 0, mismatches = 0;
  } g_verify;

  // Runs the recompiled writer, then the native one on the same state, and
  // compares what they wrote - only when neither can reach the split or
  // room-making calls (`bound` bytes fit before both ends).
  void Verify(PPCContext &ctx, uint8_t *base, const char *name, void (*recompiled)(PPCContext &, uint8_t *),
              void (*native)(PPCContext &, uint8_t *), uint32_t bound)
  {
    static FILE *log = ao2::OpenLogFile("d3d_packets.log");
    uint32_t dev = ctx.r3.u32;
    uint32_t p0 = Ld(base, dev + kWrite);
    if (uint64_t(p0) + bound >= Ld(base, dev + kEnd) || p0 > Ld(base, dev + kPreambleEnd))
    {
      ++g_verify.skipped;
      recompiled(ctx, base);
      return;
    }
    std::vector<uint8_t> before(Host(base, p0 + 4), Host(base, p0 + 4) + bound);
    PPCContext saved = ctx;
    recompiled(ctx, base);
    uint32_t p1 = Ld(base, dev + kWrite);
    std::vector<uint8_t> expected(Host(base, p0 + 4), Host(base, p0 + 4) + bound);
    std::memcpy(Host(base, p0 + 4), before.data(), bound);
    St(base, dev + kWrite, p0);
    PPCContext other = saved;
    native(other, base);
    uint32_t p2 = Ld(base, dev + kWrite);
    bool same = p1 == p2 && std::memcmp(Host(base, p0 + 4), expected.data(), bound) == 0;
    ++g_verify.compared;
    if (!same)
    {
      ++g_verify.mismatches;
      if (log && g_verify.mismatches <= 50)
      {
        std::fprintf(log, "%s mismatch: device %08X mask %016llX r5 %08X r6 %08X write %08X -> %08X (native %08X)\n",
                     name, dev, (unsigned long long)saved.r4.u64, saved.r5.u32, saved.r6.u32, p0, p1, p2);
        for (uint32_t i = 0; i + 4 <= bound && i < std::max(p1, p2) - p0; i += 4)
        {
          uint32_t want, got;
          std::memcpy(&want, expected.data() + i, 4);
          std::memcpy(&got, Host(base, p0 + 4 + i), 4);
          if (want != got)
          {
            std::fprintf(log, "  +%u: %08X, native %08X\n", i, std::byteswap(want), std::byteswap(got));
          }
        }
        std::fflush(log);
      }
      // Keep what the recompiled code wrote.
      std::memcpy(Host(base, p0 + 4), expected.data(), bound);
      St(base, dev + kWrite, p1);
    }
    if (log && g_verify.compared % 100000 == 0)
    {
      std::fprintf(log, "compared %llu, skipped %llu, mismatches %llu\n", (unsigned long long)g_verify.compared,
                   (unsigned long long)g_verify.skipped, (unsigned long long)g_verify.mismatches);
      std::fflush(log);
    }
  }

  uint32_t Bits(const PPCContext &ctx)
  {
    return uint32_t(std::popcount(ctx.r4.u64));
  }

  // ------------------------------------------------------------ Indexed draw

  uint64_t Ld64(uint8_t *base, uint32_t address)
  {
    return (uint64_t(Ld(base, address)) << 32) | Ld(base, address + 4);
  }
  void St64(uint8_t *base, uint32_t address, uint64_t value)
  {
    St(base, address, uint32_t(value >> 32));
    St(base, address + 4, uint32_t(value));
  }
  uint8_t Lb(uint8_t *base, uint32_t address)
  {
    return *Host(base, address);
  }
  // A physical address as the GPU sees it (the 0xE0000000 range 4 KB on).
  uint32_t GpuAddress(uint32_t address)
  {
    return ((((address >> 20) & 0xFFF) + 512) & 0x1000) + (address & 0x1FFFFFFF);
  }

  // Dirty state masks of the device: +0 / +8 vertex / pixel shader float
  // constants, +16 registers and shaders, +24 fetch constants and registers,
  // +32 registers; +40 the +16 bits sub_82EC4580 handles.
  constexpr uint32_t kDirty = 0;
  constexpr uint32_t kDirtyCount = 5;

  uint64_t CallMask(PPCContext &ctx, uint8_t *base, void (*fn)(PPCContext &, uint8_t *), uint32_t dev,
                    uint64_t mask)
  {
    ctx.r3.u64 = dev;
    ctx.r4.u64 = mask;
    fn(ctx, base);
    return ctx.r3.u64;
  }
  void Write(PPCContext &ctx, uint8_t *base, void (*fn)(PPCContext &, uint8_t *), uint32_t dev, uint64_t mask,
             uint32_t reg, uint32_t src)
  {
    ctx.r3.u64 = dev;
    ctx.r4.u64 = mask;
    ctx.r5.u64 = reg;
    ctx.r6.u64 = src;
    fn(ctx, base);
  }
} // namespace

extern "C" REX_FUNC(sub_82EC4CB0);
extern "C" REX_FUNC(sub_82EC4918);
extern "C" REX_FUNC(sub_82EC49D8);
extern "C" REX_FUNC(sub_82EC4B58);
extern "C" REX_FUNC(sub_82EC5AD8);
extern "C" REX_FUNC(sub_82EC4580);
extern "C" REX_FUNC(sub_82EBFD20);

namespace
{
  // sub_82EBE430 (r3 = device, r4 = primitive type, r5 = base index, r6 =
  // first index, r7 = index count): the dirty state's packets, then
  // VGT_INDX_OFFSET (0x2102) and DRAW_INDX. Counts over 65535 (drawn in
  // pieces) are left to the recompiled code. The shader setup
  // (sub_82EC5AD8, sub_82EC4580) stays recompiled.
  void DrawIndexed(PPCContext &ctx, uint8_t *base)
  {
    uint32_t dev = ctx.r3.u32, prim = ctx.r4.u32, base_index = ctx.r5.u32, first = ctx.r6.u32,
             count = ctx.r7.u32;
    uint64_t dirty[kDirtyCount];
    for (uint32_t i = 0; i < kDirtyCount; ++i)
    {
      dirty[i] = Ld64(base, dev + kDirty + i * 8);
    }
    if (uint64_t m = dirty[0])
    {
      Write(ctx, base, sub_82EC4CB0, dev, m, 0x4000, dev + 1920);
      St64(base, dev + 0, 0);
    }
    if (uint64_t m = dirty[1])
    {
      Write(ctx, base, sub_82EC4CB0, dev, m, 0x4400, dev + 6016);
      St64(base, dev + 8, 0);
    }
    if (uint64_t m = dirty[2])
    {
      if (m & 0x1E0000)
      {
        m = CallMask(ctx, base, sub_82EC5AD8, dev, m);
      }
      if (Ld64(base, dev + 40) & m)
      {
        ctx.r5.u64 = Ld(base, dev + 10560);
        m = CallMask(ctx, base, sub_82EC4580, dev, m);
      }
      if (m & 0xFFF)
      {
        Write(ctx, base, sub_82EC4918, dev, m << 52, 0x2200, dev + 10548);
      }
      if (m & 0x1F000)
      {
        Write(ctx, base, sub_82EC4918, dev, (m << 47) & 0xF800000000000000ull, 0x2180, dev + 10528);
      }
      if (m & 0x03FFFC0000000000ull)
      {
        Write(ctx, base, sub_82EC4918, dev, (m << 6) & 0xFFFF000000000000ull, 0x2000, dev + 10368);
      }
      if (m & 0x000003FFFFE00000ull)
      {
        Write(ctx, base, sub_82EC4918, dev, (m << 22) & 0xFFFFF80000000000ull, 0x2100, dev + 10444);
      }
      St64(base, dev + 16, 0);
    }
    if (uint64_t m = dirty[3])
    {
      if (m & 0xFFFFFFFF)
      {
        ctx.r3.u64 = dev;
        ctx.r4.u64 = m << 32;
        sub_82EC4B58(ctx, base);
      }
      if (m & 0x007FFFFC00000000ull)
      {
        Write(ctx, base, sub_82EC4918, dev, (m << 9) & 0xFFFFF80000000000ull, 0x2280, dev + 10596);
      }
      St64(base, dev + 24, 0);
    }
    if (uint64_t m = dirty[4])
    {
      if (m & 0x3FFFFFFFFFull)
      {
        Write(ctx, base, sub_82EC4918, dev, (m << 26) & 0xFFFFFFFFFC000000ull, 0x2300, dev + 10680);
      }
      if (m & 0x00003FC000000000ull)
      {
        Write(ctx, base, sub_82EC4918, dev, (m << 18) & 0xFF00000000000000ull, 0x2380, dev + 10832);
      }
      if (m & 0x007E000000000000ull)
      {
        ctx.r3.u64 = dev;
        ctx.r4.u64 = (m << 9) & 0xFC00000000000000ull;
        sub_82EC49D8(ctx, base);
      }
      if (m & (1ull << 56))
      {
        Write(ctx, base, sub_82EC4918, dev, 0xFFFFFFFFFF000000ull, 0x4900, dev + 10112);
      }
      St64(base, dev + 32, 0);
    }

    uint32_t p = Ld(base, dev + kWrite);
    if (p > Ld(base, dev + kPreambleEnd))
    {
      p = MakeRoom(ctx, base, dev);
    }
    St(base, p + 4, 0x2102);
    St(base, p + 8, base_index);
    p += 8;
    uint32_t indices = Ld(base, dev + 12444);
    uint32_t index_base = Ld(base, indices + 24), index_flags = Ld(base, indices + 0);
    uint8_t select = Lb(base, dev + 12195);
    uint32_t source = (Lb(base, dev + 12130 + select) | (select ? 0x100u : 0u)) & 0x13F;
    uint32_t initiator = (count << 16) | (prim & 0x3F);
    uint32_t format = (index_flags << 1) & 0xC0000000;
    uint32_t address, size;
    if (index_flags & 0x80000000)
    {
      // 32-bit indices.
      address = GpuAddress(index_base + first * 4);
      size = ((count << 1) & 0x00FFFFFE) | format;
      initiator |= 0x800;
    }
    else
    {
      address = GpuAddress(index_base + first * 2);
      size = (count & 0x00FFFFFF) | format;
    }
    if (!(Lb(base, dev + 10940) & 1))
    {
      for (uint32_t v : {0xC0032201u, source, initiator, address, size})
      {
        St(base, p + 4, v);
        p += 4;
      }
    }
    else
    {
      // Predicated: the draw's place is recorded in the device's list (+13248).
      uint32_t slot = Ld(base, dev + 13256);
      if (slot + 16 > Ld(base, dev + 13260))
      {
        ctx.r3.u64 = dev + 13248;
        sub_82EBFD20(ctx, base);
        slot = ctx.r3.u32;
      }
      St(base, slot, p);
      St(base, dev + 13256, slot + 16);
      // The slot's GPU address with bit 0 set (rlwinm 3,30 clears it first).
      uint32_t done = GpuAddress((slot + 4) & ~1u) | 1;
      for (uint32_t v : {0xC0006000u, 0xFFFFFFFFu, 0xC0032201u, source, initiator, address, size, 0xC0006000u,
                         kNop, 0xC0015A01u, 26u, done, 0xC0004601u, 25u})
      {
        St(base, p + 4, v);
        p += 4;
      }
    }
    St(base, dev + kWrite, p);
  }

  // Verify for the draw: only where the recompiled and native runs can share
  // one state - no shader setup (it changes more of the device), no
  // predication (the list), everything before both ends.
  void VerifyDraw(PPCContext &ctx, uint8_t *base, void (*recompiled)(PPCContext &, uint8_t *))
  {
    static FILE *log = ao2::OpenLogFile("d3d_draw.log");
    static uint64_t compared = 0, skipped = 0, mismatches = 0;
    uint32_t dev = ctx.r3.u32;
    uint64_t dirty[kDirtyCount];
    uint32_t bits = 0;
    for (uint32_t i = 0; i < kDirtyCount; ++i)
    {
      dirty[i] = Ld64(base, dev + kDirty + i * 8);
      bits += uint32_t(std::popcount(dirty[i]));
    }
    uint32_t bound = bits * 80 + 1024;
    uint32_t p0 = Ld(base, dev + kWrite);
    if ((dirty[2] & 0x1E0000) || (Ld64(base, dev + 40) & dirty[2]) || (Lb(base, dev + 10940) & 1) ||
        uint64_t(p0) + bound >= Ld(base, dev + kPreambleEnd) || uint64_t(p0) + bound >= Ld(base, dev + kEnd))
    {
      ++skipped;
      recompiled(ctx, base);
      return;
    }
    std::vector<uint8_t> before(Host(base, p0 + 4), Host(base, p0 + 4) + bound);
    PPCContext saved = ctx;
    recompiled(ctx, base);
    uint32_t p1 = Ld(base, dev + kWrite);
    std::vector<uint8_t> expected(Host(base, p0 + 4), Host(base, p0 + 4) + bound);
    uint64_t expected_dirty[kDirtyCount];
    for (uint32_t i = 0; i < kDirtyCount; ++i)
    {
      expected_dirty[i] = Ld64(base, dev + kDirty + i * 8);
      St64(base, dev + kDirty + i * 8, dirty[i]);
    }
    std::memcpy(Host(base, p0 + 4), before.data(), bound);
    St(base, dev + kWrite, p0);
    PPCContext other = saved;
    DrawIndexed(other, base);
    uint32_t p2 = Ld(base, dev + kWrite);
    bool same = p1 == p2 && std::memcmp(Host(base, p0 + 4), expected.data(), bound) == 0;
    for (uint32_t i = 0; i < kDirtyCount; ++i)
    {
      same = same && Ld64(base, dev + kDirty + i * 8) == expected_dirty[i];
    }
    ++compared;
    if (!same)
    {
      ++mismatches;
      if (log && mismatches <= 50)
      {
        std::fprintf(log, "draw mismatch: device %08X prim %u base %08X first %u count %u write %08X -> %08X "
                     "(native %08X)\n",
                     dev, saved.r4.u32, saved.r5.u32, saved.r6.u32, saved.r7.u32, p0, p1, p2);
        for (uint32_t i = 0; i + 4 <= bound && i < std::max(p1, p2) - p0; i += 4)
        {
          uint32_t want, got;
          std::memcpy(&want, expected.data() + i, 4);
          std::memcpy(&got, Host(base, p0 + 4 + i), 4);
          if (want != got)
          {
            std::fprintf(log, "  +%u: %08X, native %08X\n", i, std::byteswap(want), std::byteswap(got));
          }
        }
        std::fflush(log);
      }
      std::memcpy(Host(base, p0 + 4), expected.data(), bound);
      St(base, dev + kWrite, p1);
      for (uint32_t i = 0; i < kDirtyCount; ++i)
      {
        St64(base, dev + kDirty + i * 8, expected_dirty[i]);
      }
    }
    if (log && compared % 100000 == 0)
    {
      std::fprintf(log, "compared %llu, skipped %llu, mismatches %llu\n", (unsigned long long)compared,
                   (unsigned long long)skipped, (unsigned long long)mismatches);
      std::fflush(log);
    }
  }
} // namespace

extern "C" REX_FUNC(__imp__sub_82EBE430);
extern "C" REX_FUNC(sub_82EBE430)
{
  Mode mode = GetMode();
  if (mode == Mode::kOn && ctx.r7.u32 <= 65535)
  {
    DrawIndexed(ctx, base);
  }
  else if (mode == Mode::kVerify && ctx.r7.u32 <= 65535)
  {
    VerifyDraw(ctx, base, __imp__sub_82EBE430);
  }
  else
  {
    __imp__sub_82EBE430(ctx, base);
  }
}

#define AO2_D3D_PACKETS(address, native, bound)                                  \
  extern "C" REX_FUNC(__imp__sub_##address);                                     \
  extern "C" REX_FUNC(sub_##address)                                             \
  {                                                                              \
    Mode mode = GetMode();                                                       \
    if (mode == Mode::kOn && ctx.r4.u64)                                         \
    {                                                                            \
      native(ctx, base);                                                         \
    }                                                                            \
    else if (mode == Mode::kVerify && ctx.r4.u64)                                \
    {                                                                            \
      Verify(ctx, base, #address, __imp__sub_##address, native, (bound) + 64);   \
    }                                                                            \
    else                                                                         \
    {                                                                            \
      __imp__sub_##address(ctx, base);                                           \
    }                                                                            \
  }

// ------------------------------------------------- Shader float constants
//
// sub_82EB82E0 / sub_82EB83B8 (SetVertex/PixelShaderConstantF: r3 = device,
// r4 = first constant, r5 = values (any alignment), r6 = vec4 count, r7 =
// the dirty bits): copies the values to the device's shadow (+1920 vertex =
// (r4 + 120) * 16, +6016 pixel = (r4 + 376) * 16; stvx128, 16-byte aligned)
// and ORs r7 into the dirty mask (+0 / +8). Recompiled, every float went
// through two byte swaps (lvlx/lvrx128, vor, stvx128); here one copy.
namespace
{
  template <uint32_t kFirst, uint32_t kDirtyAt>
  void ShaderConstants(PPCContext &ctx, uint8_t *base)
  {
    uint32_t dev = ctx.r3.u32, src = ctx.r5.u32, count = ctx.r6.u32;
    uint32_t to = (dev + (ctx.r4.u32 + kFirst) * 16) & ~15u;
    if (count)
    {
      std::memmove(Host(base, to), Host(base, src), size_t(count) * 16);
    }
    uint64_t dirty = Ld64(base, dev + kDirtyAt) | ctx.r7.u64;
    St64(base, dev + kDirtyAt, dirty);
    ctx.r11.u64 = dirty;
  }

  // Both on the same state: the shadow range and the dirty mask compared.
  template <uint32_t kFirst, uint32_t kDirtyAt>
  void VerifyShaderConstants(PPCContext &ctx, uint8_t *base, const char *name,
                             void (*recompiled)(PPCContext &, uint8_t *))
  {
    static FILE *log = ao2::OpenLogFile("d3d_constants.log");
    static uint64_t compared = 0, mismatches = 0;
    uint32_t dev = ctx.r3.u32, count = ctx.r6.u32;
    uint32_t to = (dev + (ctx.r4.u32 + kFirst) * 16) & ~15u;
    if (count > 256)
    {
      recompiled(ctx, base);
      return;
    }
    uint32_t bytes = count * 16;
    std::vector<uint8_t> before(Host(base, to), Host(base, to) + bytes);
    uint64_t dirty0 = Ld64(base, dev + kDirtyAt);
    PPCContext saved = ctx;
    recompiled(ctx, base);
    std::vector<uint8_t> expected(Host(base, to), Host(base, to) + bytes);
    uint64_t dirty1 = Ld64(base, dev + kDirtyAt);
    std::memcpy(Host(base, to), before.data(), bytes);
    St64(base, dev + kDirtyAt, dirty0);
    PPCContext other = saved;
    ShaderConstants<kFirst, kDirtyAt>(other, base);
    bool same = std::memcmp(Host(base, to), expected.data(), bytes) == 0 && Ld64(base, dev + kDirtyAt) == dirty1;
    ++compared;
    if (!same)
    {
      ++mismatches;
      if (log && mismatches <= 50)
      {
        std::fprintf(log, "%s mismatch: device %08X first %u values %08X count %u dirty %016llX\n", name, dev,
                     saved.r4.u32, saved.r5.u32, count, (unsigned long long)saved.r7.u64);
        std::fflush(log);
      }
      std::memcpy(Host(base, to), expected.data(), bytes);
      St64(base, dev + kDirtyAt, dirty1);
    }
    if (log && compared % 100000 == 0)
    {
      std::fprintf(log, "%s: compared %llu, mismatches %llu\n", name, (unsigned long long)compared,
                   (unsigned long long)mismatches);
      std::fflush(log);
    }
  }
} // namespace

#define AO2_D3D_CONSTANTS(address, first, dirty_at)                                                  \
  extern "C" REX_FUNC(__imp__sub_##address);                                                         \
  extern "C" REX_FUNC(sub_##address)                                                                 \
  {                                                                                                  \
    Mode mode = GetMode();                                                                           \
    if (mode == Mode::kOn)                                                                           \
    {                                                                                                \
      ShaderConstants<first, dirty_at>(ctx, base);                                                   \
    }                                                                                                \
    else if (mode == Mode::kVerify)                                                                  \
    {                                                                                                \
      VerifyShaderConstants<first, dirty_at>(ctx, base, #address, __imp__sub_##address);             \
    }                                                                                                \
    else                                                                                             \
    {                                                                                                \
      __imp__sub_##address(ctx, base);                                                               \
    }                                                                                                \
  }

AO2_D3D_CONSTANTS(82EB82E0, 120, 0)
AO2_D3D_CONSTANTS(82EB83B8, 376, 8)

// Bounds of what one call writes: values, plus a header and alignment NOPs per run.
AO2_D3D_PACKETS(82EC4918, Registers, Bits(ctx) * 8)
AO2_D3D_PACKETS(82EC4CB0, FloatConstants, Bits(ctx) * 80)
AO2_D3D_PACKETS(82EC49D8, Preamble16, 52 + Bits(ctx) * 24)
AO2_D3D_PACKETS(82EC4B58, FetchConstants, 16 + Bits(ctx) * 32)
