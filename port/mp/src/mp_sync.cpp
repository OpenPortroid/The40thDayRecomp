#include "guest_call.h"
#include "mp_mouse.h"
#include "ue3_reflect.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <chrono>
#include <vector>

REXCVAR_DEFINE_BOOL(ao2_mp_solo, false, "Online", "Allow a one-player Versus lobby to start.");
REXCVAR_DEFINE_BOOL(ao2_mp_sync_log, false, "Online",
                    "Log Versus positions, damage and movement corrections.");

namespace {
using namespace ao2::ue3;
using ao2::guest::LoadU32;
using ao2::guest::StoreU32;
using Clock = std::chrono::steady_clock;

// TU3 copies the lobby minimum from settings +888 to the advertised
// minimum (+D10) and the ready/countdown threshold (+458).
void Minimum(uint8_t *base, uint32_t addr) {
  auto n = LoadU32(base, addr);
  if (n > 1 && n <= 10) {
    StoreU32(base, addr, 1);
    REXLOG_INFO("MP solo: minimum {} -> 1 at {:08X}", n, addr);
  }
}

struct Fields {
  int loc, pri, id, hp, velocity;
};
const Fields &Layout(const uint8_t *base) {
  static const Fields fields{
      PropertyOffset(base, "Actor", "Location"), PropertyOffset(base, "Pawn", "PlayerReplicationInfo"),
      PropertyOffset(base, "PlayerReplicationInfo", "PlayerID"), PropertyOffset(base, "Pawn", "Health"),
      PropertyOffset(base, "Actor", "Velocity")};
  return fields;
}
int Value(const uint8_t *base, uint32_t obj, int off) {
  return obj && off > 0 && off < 0x8000 && IsReadableRange(base, obj + off, 4) ? int(LoadU32(base, obj + off))
                                                                               : -1;
}
int Player(const uint8_t *base, uint32_t pawn) {
  auto f = Layout(base);
  auto pri = uint32_t(Value(base, pawn, f.pri));
  return IsLive(base, pri) ? Value(base, pri, f.id) : -1;
}
struct Vec {
  float x{}, y{}, z{};
};
float Float(uint32_t bits) { return std::bit_cast<float>(bits); }
Vec Vector(const uint8_t *base, uint32_t p, int off) {
  if (!p || off <= 0 || off >= 0x8000 || !IsReadableRange(base, p + off, 12))
    return {};
  return {Float(LoadU32(base, p + off)), Float(LoadU32(base, p + off + 4)),
          Float(LoadU32(base, p + off + 8))};
}
uint32_t Local(const uint8_t *base) {
  auto c = mp_mouse::LocalController();
  return IsLive(base, c) && IsReadableRange(base, c + 1552, 4) ? LoadU32(base, c + 1552) : 0;
}
void Movement(const uint8_t *base, uint32_t p, Vec before, const std::string &name) {
  if (!IsLive(base, p))
    return;
  auto v = Vector(base, p, Layout(base).loc);
  REXLOG_INFO("MP sync movement source={} id={} pawn={:08X} before={:.2f},{:.2f},{:.2f} "
              "after={:.2f},{:.2f},{:.2f} delta={:.2f},{:.2f},{:.2f}",
              name, Player(base, p), p, before.x, before.y, before.z, v.x, v.y, v.z, v.x - before.x,
              v.y - before.y, v.z - before.z);
}
} // namespace

void VersusSyncSample(const uint8_t *base) {
  if (!REXCVAR_GET(ao2_mp_sync_log))
    return;
  static Clock::time_point next{}, refresh{};
  auto now = Clock::now();
  if (now < next)
    return;
  next = now + std::chrono::milliseconds(50);
  ScanScope scan;
  auto local = Local(base);
  if (!mp_mouse::LocalController())
    return;
  auto &f = Layout(base);
  static bool logged = false;
  if (!logged) {
    REXLOG_INFO("MP sync layout location={} pri={} playerID={} health={} velocity={}", f.loc, f.pri, f.id,
                f.hp, f.velocity);
    logged = true;
  }
  static std::vector<uint32_t> pawns;
  static uint32_t cls{};
  if (!local && pawns.empty())
    return;
  if (now >= refresh) {
    refresh = now + std::chrono::milliseconds(500);
    pawns.clear();
    cls = FindClass(base, "Pawn");
    if (cls) {
      // Filter on the TakeDamage virtual slot before walking class ancestry.
      for (uint32_t i = 0, n = ObjectCount(base); i < n; ++i) {
        auto p = ObjectAt(base, i);
        if (!p || !IsReadableRange(base, p, 4))
          continue;
        auto table = LoadU32(base, p);
        if (table >= 0x82000000 && table < 0x82280000 && LoadU32(base, table + 0x170) == 0x82ECA740 &&
            IsA(base, p, cls) && Player(base, p) >= 0)
          pawns.push_back(p);
      }
    }
  }
  auto sample = [&](uint32_t p) {
    if (!IsLive(base, p) || !IsA(base, p, cls))
      return;
    auto v = Vector(base, p, f.loc), vel = Vector(base, p, f.velocity);
    REXLOG_INFO("MP sync pos id={} local={} pawn={:08X} role={} xyz={:.2f},{:.2f},{:.2f} "
                "vel={:.2f},{:.2f},{:.2f} hp={}",
                Player(base, p), p == local, p, unsigned(base[p + 0x5a]), v.x, v.y, v.z, vel.x, vel.y, vel.z,
                Value(base, p, f.hp));
  };
  if (local)
    sample(local);
  for (auto p : pawns)
    if (p != local)
      sample(p);
}

// AO3MPPawn.TakeDamage, vtable +170. The hit vector spans r6 and the
// upper half of r7. Damage requested may differ from actual health loss.
extern "C" REX_FUNC(__imp__mp_sub_82ECA740);
extern "C" REX_FUNC(mp_sub_82ECA740) {
  if (!REXCVAR_GET(ao2_mp_sync_log))
    return __imp__mp_sub_82ECA740(ctx, base);
  auto p = ctx.r3.u32, c = ctx.r5.u32;
  auto hp = Layout(base).hp;
  int before = Value(base, p, hp), target = Player(base, p), damage = ctx.r4.s32;
  int attacker =
      IsLive(base, c) && IsReadableRange(base, c + 1552, 4) ? Player(base, LoadU32(base, c + 1552)) : -1;
  Vec hit{Float(uint32_t(ctx.r6.u64 >> 32)), Float(ctx.r6.u32), Float(uint32_t(ctx.r7.u64 >> 32))};
  __imp__mp_sub_82ECA740(ctx, base);
  REXLOG_INFO(
      "MP sync damage attacker={} target={} pawn={:08X} requested={} hp={} -> {} hit={:.2f},{:.2f},{:.2f}",
      attacker, target, p, damage, before, IsLive(base, p) ? Value(base, p, hp) : -1, hit.x, hit.y, hit.z);
}

// UObject.ProcessEvent, reached through AActor's +F4 virtual dispatch.
// Record the actual result even when a stale adjustment was ignored.
extern "C" REX_FUNC(__imp__mp_sub_8337B2E0);
extern "C" REX_FUNC(mp_sub_8337B2E0) {
  if (ctx.r3.u32 && ctx.r3.u32 == mp_mouse::LocalController() && REXCVAR_GET(ao2_mp_sync_log)) {
    auto name = ObjectName(base, ctx.r4.u32);
    if (name.find("AdjustPosition") != std::string::npos || name.find("Correct") != std::string::npos ||
        name.find("ClientSetLocation") != std::string::npos || name.find("AdjustPos") != std::string::npos) {
      auto p = Local(base);
      auto before = Vector(base, p, Layout(base).loc);
      __imp__mp_sub_8337B2E0(ctx, base);
      Movement(base, p, before, name);
      return;
    }
  }
  __imp__mp_sub_8337B2E0(ctx, base);
}

// Also capture script relocations with their caller, including teleports.
extern "C" REX_FUNC(__imp__mp_sub_831941A0);
extern "C" REX_FUNC(mp_sub_831941A0) {
  auto p = ctx.r3.u32;
  if (REXCVAR_GET(ao2_mp_sync_log) && p && p == Local(base)) {
    auto name = ObjectName(base, LoadU32(base, ctx.r4.u32 + 4));
    auto before = Vector(base, p, Layout(base).loc);
    __imp__mp_sub_831941A0(ctx, base);
    Movement(base, p, before, "SetLocation/" + name);
    return;
  }
  __imp__mp_sub_831941A0(ctx, base);
}

extern "C" REX_FUNC(__imp__mp_sub_82E19ED8);
extern "C" REX_FUNC(mp_sub_82E19ED8) {
  if (REXCVAR_GET(ao2_mp_solo))
    Minimum(base, ctx.r4.u32 + 0x888);
  __imp__mp_sub_82E19ED8(ctx, base);
}

// Playlist changes can reload the threshold. Keep the original checks for
// readiness and the countdown, including the zero-player case.
#define MP_READY(fn)                                                                                         \
  extern "C" REX_FUNC(__imp__mp_sub_##fn);                                                                   \
  extern "C" REX_FUNC(mp_sub_##fn) {                                                                         \
    if (REXCVAR_GET(ao2_mp_solo))                                                                            \
      Minimum(base, ctx.r3.u32 + 0x458);                                                                     \
    __imp__mp_sub_##fn(ctx, base);                                                                           \
  }
MP_READY(82E183A0)
MP_READY(82E19C98)
MP_READY(82E3A300)
#undef MP_READY
