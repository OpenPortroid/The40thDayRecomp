// text_probe.cpp - Logs the HUD's text measuring (ao2_text_probe): the
// string's bytes, the font and the size the engine got, once per string.
// sub_828FDEE8 (r3 font, f1 f2 scale, r6 r7 out width / height, r8 the
// 8-bit text) measures the context prompts before they are centered.
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "ue3_reflect.h"

REXCVAR_DEFINE_BOOL(ao2_text_probe, false, "Debug", "Log the HUD's text measuring (string bytes, font, size)");

namespace
{
  uint32_t Load32(const uint8_t *base, uint32_t a)
  {
    uint32_t v;
    std::memcpy(&v, base + a, 4);
    return __builtin_bswap32(v);
  }

  std::string Bytes(const uint8_t *base, uint32_t at)
  {
    std::string hex, text;
    for (uint32_t i = 0; at && i < 96; ++i)
    {
      uint8_t c = base[at + i];
      if (!c)
        break;
      char b[4];
      std::snprintf(b, sizeof(b), "%02X", c);
      hex += b;
      text += c >= 0x20 && c < 0x7F ? char(c) : '.';
    }
    return text + " [" + hex + "]";
  }

  std::mutex g_mutex;
  std::set<std::string> g_seen;
} // namespace

extern "C" REX_FUNC(__imp__sub_828FDEE8);
extern "C" REX_FUNC(sub_828FDEE8)
{
  if (!REXCVAR_GET(ao2_text_probe))
  {
    __imp__sub_828FDEE8(ctx, base);
    return;
  }
  uint32_t font = ctx.r3.u32, text = ctx.r8.u32, out_w = ctx.r6.u32, out_h = ctx.r7.u32;
  double sx = ctx.f1.f64, sy = ctx.f2.f64;
  __imp__sub_828FDEE8(ctx, base);
  std::string line = ao2::ue3::ObjectName(base, font) + " " + Bytes(base, text);
  std::lock_guard lock(g_mutex);
  if (g_seen.size() < 400 && g_seen.insert(line).second)
    REXLOG_INFO("text_probe: {} scale {:.2f},{:.2f} -> {} x {}", line, sx, sy, int32_t(Load32(base, out_w)),
                int32_t(Load32(base, out_h)));
}
