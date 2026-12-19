// UE3 package blocks, after the IO worker has read the complete XMem stream.
#include <cstdint>
#include <cstring>
#include <vector>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/lzx.h>
#include "mp_mode.h"

REXCVAR_DEFINE_BOOL(ao2_package_lzx, true, "Gameplay", "Use the host LZX decoder for campaign package blocks");
REXCVAR_DEFINE_BOOL(ao2_verify_lzx, false, "Debug", "Compare host and guest package decoding, keeping guest output");

namespace
{
  constexpr uint32_t kBlock = 0x20000;

  bool Decode(const uint8_t *src, uint32_t size, uint8_t *dst, uint32_t remaining)
  {
    // The guest passes size - 4 to XMemDecompress. Remove only the frame
    // headers. The dictionary spans the 32 KiB frames within this block.
    thread_local std::vector<uint8_t> raw;
    const uint32_t output_size = remaining;
    raw.clear();
    // Five zero bytes terminate the stream, followed by four bytes of padding.
    if (size <= 5 || std::memcmp(src + size - 5, "\0\0\0\0", 5))
      return false;
    size -= 5;
    for (uint32_t pos = 0; pos < size;)
    {
      const uint8_t *p = src + pos;
      bool last = *p == 0xff;
      uint32_t header = last ? 5 : 2;
      if (header > size - pos)
        return false;
      uint32_t bytes = last ? (p[1] << 8 | p[2]) : 0x8000;
      uint32_t packed = p[header - 2] << 8 | p[header - 1];
      pos += header;
      if (!bytes || bytes > 0x8000 || bytes > remaining || !packed || packed > size - pos ||
          (last && bytes != remaining))
        return false;
      raw.insert(raw.end(), src + pos, src + pos + packed);
      remaining -= bytes;
      pos += packed;
    }
    return remaining == 0 && lzx_decompress(raw.data(), raw.size(), dst, output_size, kBlock, nullptr, 0) == 0;
  }
}

extern "C" REX_FUNC(__imp__sub_826DF838);
extern "C" REX_FUNC(sub_826DF838)
{
  uint32_t dst = ctx.r3.u32, bytes = ctx.r4.u32, src = ctx.r5.u32, size = ctx.r6.u32;
  if (!ao2::mp::IsVersus() && REXCVAR_GET(ao2_package_lzx) && bytes && bytes <= kBlock &&
      size > 4 && size <= kBlock + 4096 && src && dst && src <= 0x80000000u - size && dst <= 0x80000000u - bytes)
  {
    // Preserve the guest's synchronization for its special allocation pool.
    uint32_t pool = __builtin_bswap32(*reinterpret_cast<volatile uint32_t *>(base + 0x837E1094));
    uint32_t length = __builtin_bswap32(*reinterpret_cast<volatile uint32_t *>(base + 0x837E1098));
    if (src - pool >= length && dst - pool >= length)
    {
      thread_local std::vector<uint8_t> decoded;
      decoded.resize(bytes);
      bool ok = Decode(base + src, size - 4, decoded.data(), bytes);
      if (REXCVAR_GET(ao2_verify_lzx))
      {
        __imp__sub_826DF838(ctx, base);
        REXLOG_INFO("package comparison {} {} {} {}", size, bytes, ok,
                    ok && ctx.r3.u32 && !std::memcmp(base + dst, decoded.data(), bytes));
        return;
      }
      if (ok)
      {
        std::memcpy(base + dst, decoded.data(), bytes);
        ctx.r3.u64 = 1;
        return;
      }
    }
  }
  __imp__sub_826DF838(ctx, base);
}
