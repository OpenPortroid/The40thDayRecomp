// coop_debug.cpp - Tracing for online co-op (EA Plasma lobby, join flow).
//
// EA's network library (DirtySock / Plasma) sends its debug output to a sink
// object ([0x8380731C], vtable 0x82278C84: +16 Print(this, text), +20
// Printf(this, size_hint, fmt, ...) sub_82357B48, which Print calls too); the
// retail game installs no output device, so the text is formatted and dropped.
// --ao2_coop_debug=true writes it to coop_debug.log in the working directory.
#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdarg>
#include <cstring>
#include <string>
#include <cstdio>
#include <mutex>

#include <windows.h>

#include "log_files.h"
#include "coop.h"

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_coop_debug, false, "Debug", "Log the online co-op lobby flow to coop_debug.log");

namespace
{
  std::mutex g_log_mutex;
  std::atomic<bool> g_network_stats_active{false};
  std::atomic<uint32_t> g_desync_count{0};

  void Log(const char *fmt, ...)
  {
    if (!REXCVAR_GET(ao2_coop_debug))
    {
      return;
    }
    std::lock_guard lock(g_log_mutex);
    static FILE *f = ao2::OpenLogFile("coop_debug.log");
    if (!f)
    {
      return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(f, "[%02u:%02u:%02u.%03u] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fflush(f);
  }

  void LogStack()
  {
    if (!REXCVAR_GET(ao2_coop_debug))
    {
      return;
    }
    void *frames[32];
    USHORT n = RtlCaptureStackBackTrace(1, 32, frames, nullptr);
    auto exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    char line[32 * 12] = {};
    size_t used = 0;
    for (USHORT i = 0; i < n && used + 12 < sizeof(line); i++)
    {
      auto a = reinterpret_cast<uintptr_t>(frames[i]);
      if (a > exe && a - exe < 0x10000000)
      {
        used += std::snprintf(line + used, sizeof(line) - used, " %llX", (unsigned long long)(a - exe));
      }
    }
    Log("  stack:%s", line);
  }
} // namespace

namespace
{
  uint64_t GuestArg(PPCContext &ctx, uint8_t *base, int index)
  {
    // r3..r10, then the caller's parameter save area (8 bytes per slot).
    switch (index)
    {
    case 0: return ctx.r3.u64;
    case 1: return ctx.r4.u64;
    case 2: return ctx.r5.u64;
    case 3: return ctx.r6.u64;
    case 4: return ctx.r7.u64;
    case 5: return ctx.r8.u64;
    case 6: return ctx.r9.u64;
    case 7: return ctx.r10.u64;
    }
    uint32_t a = ctx.r1.u32 + 16 + 8 * index;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
    {
      v = (v << 8) | base[a + i];
    }
    return v;
  }

  std::string GuestString(uint8_t *base, uint32_t addr, size_t max = 256)
  {
    std::string s;
    if (addr < 0x10000)
    {
      return "(null)";
    }
    for (size_t i = 0; i < max && base[addr + i]; i++)
    {
      char c = char(base[addr + i]);
      s += (c == '\n' || c == '\r') ? ' ' : c;
    }
    return s;
  }

  // Minimal printf for guest varargs (fmt is argument number fmt_index).
  std::string GuestFormat(PPCContext &ctx, uint8_t *base, int fmt_index)
  {
    std::string fmt = GuestString(base, uint32_t(GuestArg(ctx, base, fmt_index)), 512);
    std::string out;
    int arg = fmt_index + 1;
    for (size_t i = 0; i < fmt.size(); i++)
    {
      if (fmt[i] != '%')
      {
        out += fmt[i];
        continue;
      }
      size_t j = i + 1;
      std::string spec = "%";
      while (j < fmt.size() && std::strchr("-+ #0123456789.hlLzjt", fmt[j]))
      {
        spec += fmt[j++];
      }
      if (fmt.compare(j, 3, "I64") == 0) // MSVC's 64-bit size
      {
        spec += "ll";
        j += 3;
      }
      if (j >= fmt.size())
      {
        break;
      }
      char conv = fmt[j];
      i = j;
      if (conv == '%')
      {
        out += '%';
        continue;
      }
      uint64_t v = GuestArg(ctx, base, arg++);
      char buf[512];
      std::string clean;
      for (char c : spec)
      {
        if (c != 'h' && c != 'l' && c != 'L' && c != 'z' && c != 'j' && c != 't')
        {
          clean += c;
        }
      }
      switch (conv)
      {
      case 's':
        std::snprintf(buf, sizeof(buf), (clean + "s").c_str(), GuestString(base, uint32_t(v)).c_str());
        break;
      case 'c':
        std::snprintf(buf, sizeof(buf), "%c", char(v));
        break;
      case 'f': case 'g': case 'e':
      {
        double d;
        std::memcpy(&d, &v, 8);
        std::snprintf(buf, sizeof(buf), (clean + conv).c_str(), d);
        break;
      }
      case 'd': case 'i':
        std::snprintf(buf, sizeof(buf), (clean + "lld").c_str(),
                      spec.find("ll") != std::string::npos ? (long long)v : (long long)int32_t(v));
        break;
      default: // u x X p o
        std::snprintf(buf, sizeof(buf), (clean + "ll" + (conv == 'p' ? 'x' : conv)).c_str(),
                      spec.find("ll") != std::string::npos ? (unsigned long long)v
                                                            : (unsigned long long)uint32_t(v));
        break;
      }
      out += buf;
    }
    while (!out.empty() && out.back() == ' ')
    {
      out.pop_back();
    }
    return out;
  }
} // namespace

extern "C" REX_FUNC(__imp__sub_82357B48);
extern "C" REX_FUNC(sub_82357B48)
{
  if (REXCVAR_GET(ao2_coop_debug))
  {
    std::string text = GuestFormat(ctx, base, 2);
    Log("ea: %s", text.c_str());
    // Who ends the game or drops a player: the guest callers (back chain at [r1],
    // return address at -8 from the caller's stack pointer).
    if (text.find("EndGame") != std::string::npos || text.find("leave") != std::string::npos ||
        text.find("Leave") != std::string::npos || text.find("timeout") != std::string::npos ||
        text.find("Timeout") != std::string::npos)
    {
      // A guest word, false where the host page is not committed (the frame
      // above the outermost one is past the top of the stack).
      auto Load32 = [&](uint32_t a, uint32_t &v) {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery(base + a, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            static_cast<const uint8_t *>(info.BaseAddress) + info.RegionSize < base + a + 4)
        {
          return false;
        }
        v = uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
        return true;
      };
      std::string chain;
      uint32_t sp = ctx.r1.u32;
      for (int i = 0; i < 24 && sp >= 0x70000000 && sp < 0x7F000000; ++i)
      {
        uint32_t back = 0, ret = 0;
        if (!Load32(sp, back) || back <= sp || back >= 0x7F000000 || !Load32(back - 8, ret))
        {
          break;
        }
        char word[12];
        std::snprintf(word, sizeof(word), " %08X", ret);
        chain += word;
        sp = back;
      }
      Log("  guest callers:%s", chain.c_str());
    }
  }
  __imp__sub_82357B48(ctx, base);
}

// ---------------------------------------------------------------------------
// The accepted invite's way through the game (with ao2_coop_debug)
// ---------------------------------------------------------------------------

namespace
{
  uint32_t Load32(const uint8_t *base, uint32_t addr)
  {
    return uint32_t(base[addr]) << 24 | uint32_t(base[addr + 1]) << 16 | uint32_t(base[addr + 2]) << 8 | base[addr + 3];
  }
} // namespace

// XN_LIVE_INVITE_ACCEPTED handler: XInviteGetAcceptedInfo, then the Plasma
// manager's listener.
extern "C" REX_FUNC(__imp__sub_82D64B20);
extern "C" REX_FUNC(sub_82D64B20)
{
  Log("invite: notification handler (user %u)", ctx.r4.u32);
  __imp__sub_82D64B20(ctx, base);
}

// Plasma manager: the pending accepted invite is acted on.
extern "C" REX_FUNC(__imp__sub_82C823F8);
extern "C" REX_FUNC(sub_82C823F8)
{
  uint32_t self = ctx.r3.u32;
  Log("invite: process this=%08X front_end=%u invitee=%08X%08X conn=%08X", self, base[self + 7217],
      Load32(base, self + 420), Load32(base, self + 424), Load32(base, self + 6104));
  __imp__sub_82C823F8(ctx, base);
  Log("invite: process done, joining=%u user=%u", Load32(base, self + 432), Load32(base, self + 308));
}

// Plasma manager's event to its listeners (r4 = &event id).
extern "C" REX_FUNC(__imp__sub_82C7E8B8);
extern "C" REX_FUNC(sub_82C7E8B8)
{
  if (REXCVAR_GET(ao2_coop_debug))
  {
    Log("plasma event %u", Load32(base, ctx.r4.u32));
    LogStack();
  }
  __imp__sub_82C7E8B8(ctx, base);
}

// Front end: "join in progress" popup for an accepted invite, and its answer.
extern "C" REX_FUNC(__imp__sub_824F6878);
extern "C" REX_FUNC(sub_824F6878)
{
  Log("invite: front end popup (user %u)", ctx.r4.u32);
  __imp__sub_824F6878(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_824F6990);
extern "C" REX_FUNC(sub_824F6990)
{
  Log("invite: popup answered %d", ctx.r4.s32);
  __imp__sub_824F6990(ctx, base);
}

// The lockstep's checksum comparison (sub_82C9AC78) found this machine's and
// the partner's records of a frame different: r4 = which checksum, r5 = the
// frame (what the game's desync telemetry reports as "c:%d,f:%d").
extern "C" REX_FUNC(__imp__sub_82C91BC8);
extern "C" REX_FUNC(sub_82C91BC8)
{
  ao2::coop::UpdateNetworkStats(base);
  if (ao2::coop::NetworkStatsActive())
  {
    const uint32_t count = ++g_desync_count;
    if (count <= 20 || count % 1000 == 0)
      Log("DESYNC #%u: checksum %d differs on frame %d", count, ctx.r4.s32, ctx.r5.s32);
  }
  __imp__sub_82C91BC8(ctx, base);
}

namespace ao2::coop
{
  void UpdateNetworkStats(const uint8_t *base)
  {
    const bool active = InNetworkGame(base);
    if (active != g_network_stats_active.load())
    {
      g_desync_count = 0;
      g_network_stats_active = active;
    }
  }

  bool NetworkStatsActive()
  {
    return g_network_stats_active.load();
  }

  uint32_t DesyncCount()
  {
    return g_desync_count.load();
  }
}

// The lockstep's barrier (sub_82C99FA0, r3 = the barrier object [0x837BD7D4]):
// counts this machine's arrivals at +4, sends them (message 1199/70) and waits,
// pumping the network and sleeping, until the partner's count (Plasma manager
// +392) equals it. After +36 seconds (60) of real time it sets +32 and ends the
// network game (sub_82C66638 -> GameManagerHostedGame::EndGame). The checkpoint
// reload after a death (sub_82DDDDB0, coop_reload.cpp) is one of its callers.
extern "C" REX_FUNC(__imp__sub_82C99FA0);
extern "C" REX_FUNC(sub_82C99FA0)
{
  uint32_t self = ctx.r3.u32, lr = uint32_t(ctx.lr);
  uint32_t plasma = Load32(base, 0x837BD7E0);
  uint32_t sync = Load32(base, 0x837BD7CC);
  uint32_t frame = sync ? Load32(base, sync + 96) : 0;
  Log("barrier: enter (from %08X) frame %d own %u partner %u active %u ended %u", lr, int32_t(frame),
      Load32(base, self + 4), plasma ? Load32(base, plasma + 392) : 0, Load32(base, self + 8), Load32(base, self + 32));
  auto start = GetTickCount64();
  __imp__sub_82C99FA0(ctx, base);
  Log("barrier: left after %llu ms -> %u, partner %u, ended %u", (unsigned long long)(GetTickCount64() - start),
      ctx.r3.u32, plasma ? Load32(base, plasma + 392) : 0, Load32(base, self + 32));
}

// Every network sync point (sub_82C9AB98: r5 nonzero = wait at the barrier
// above): who asks, and whether it waits.
extern "C" REX_FUNC(__imp__sub_82C9AB98);
extern "C" REX_FUNC(sub_82C9AB98)
{
  uint32_t sync = Load32(base, 0x837BD7CC);
  Log("sync point: from %08X wait %u r4=%08X frame %d", uint32_t(ctx.lr), ctx.r5.u32, ctx.r4.u32,
      int32_t(sync ? Load32(base, sync + 96) : 0));
  __imp__sub_82C9AB98(ctx, base);
}
