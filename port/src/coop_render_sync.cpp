// coop_render_sync.cpp - Online co-op: every character counts as just drawn.
//
// The renderer writes the time an actor or component was last drawn
// (Actor.LastRenderTime +172, PrimitiveComponent.LastRenderTime +460), and
// the simulation reads it: a skeletal mesh not drawn lately updates its
// animation and bones differently. Each machine draws its own player's view,
// so a character on one player's screen and off the other's is animated
// differently on the two machines - and the shots start from its pose
// (desyncs of 2026-10-31: a shot's ray off in the last bits of a float, a
// root motion turn off by one unit; tools/rand_diff.py, checksum_diff.py).
//
// In a network game, right before every world tick (coop_checksum.cpp's
// hook), every pawn of WorldInfo.PawnList (Pawn.NextPawn) and its weapon -
// the actors and every primitive component of theirs (Actor.AllComponents) -
// get LastRenderTime = WorldInfo.TimeSeconds on both machines, whatever was
// drawn: they all animate as seen. More animation work for the characters
// off screen.
//
// The skeletal meshes' LogicalLODLevel (SkeletalMeshComponent +1156, AO2's
// own; AO2Character.OnChangedLogicalLOD) differed between the machines too
// (a guard 2 on one, 0 on the other: it follows each player's view). It is
// set to 0 (the full one) at the same point and after the viewport's LOD
// calculation. The renderer still chooses its own visual LOD. render_sync.log counts, a line
// a second, the meshes whose level changed between world ticks (outside the
// simulation) and inside them (the simulation sets it itself).
#include "coop.h"
#include "guest_call.h"
#include "log_files.h"
#include "ue3_reflect.h"

#include <bit>
#include <chrono>
#include <cstdio>
#include <unordered_map>
#include <vector>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(ao2_coop_force_rendered, true, "Online",
                    "Online co-op: every character and its weapon counts as drawn on each simulation step, so off "
                    "screen ones animate the same on both machines");

namespace
{
  using ao2::guest::LoadU32;
  using ao2::guest::StoreU32;

  struct AnimationFlag
  {
    const char *name;
    bool set;
    int32_t offset = -1;
    uint32_t mask = 0;
  };

  struct Offsets
  {
    int32_t world_info = -1, time_seconds = -1, pawn_list = -1, next_pawn = -1, weapon = -1, all_components = -1,
            actor_render = -1, component_render = -1;
    int32_t logical_lod = -1;
    AnimationFlag flags[4] = {{"bUpdateSkelWhenNotRendered", true}, {"bTickAnimNodesWhenNotRendered", true},
                              {"bIgnoreControllersWhenNotRendered", false}, {"bEnableUpdateRateOptimizations", false}};
    uint32_t primitive = 0, skeletal = 0;
    bool ok = false;
  };

  // LogicalLODLevel of the meshes this machine forced, as the last world tick
  // left it; the changes counted for render_sync.log.
  thread_local std::unordered_map<uint32_t, uint32_t> g_lod_after_tick;
  std::vector<uint32_t> g_forced_meshes;
  uint32_t g_lod_between = 0, g_lod_in_tick = 0, g_meshes = 0, g_ticks = 0;

  const Offsets &Get(const uint8_t *base)
  {
    static Offsets o;
    static bool done = false;
    if (!done)
    {
      done = true;
      o.world_info = ao2::ue3::PropertyOffset(base, "Actor", "WorldInfo");
      o.time_seconds = ao2::ue3::PropertyOffset(base, "WorldInfo", "TimeSeconds");
      o.pawn_list = ao2::ue3::PropertyOffset(base, "WorldInfo", "PawnList");
      o.next_pawn = ao2::ue3::PropertyOffset(base, "Pawn", "NextPawn");
      o.weapon = ao2::ue3::PropertyOffset(base, "Pawn", "Weapon");
      o.all_components = ao2::ue3::PropertyOffset(base, "Actor", "AllComponents");
      o.actor_render = ao2::ue3::PropertyOffset(base, "Actor", "LastRenderTime");
      o.component_render = ao2::ue3::PropertyOffset(base, "PrimitiveComponent", "LastRenderTime");
      o.primitive = ao2::ue3::FindClass(base, "PrimitiveComponent");
      o.skeletal = ao2::ue3::FindClass(base, "SkeletalMeshComponent");
      o.logical_lod = ao2::ue3::PropertyOffset(base, "SkeletalMeshComponent", "LogicalLODLevel");
      for (auto &flag : o.flags)
        ao2::ue3::BoolProperty(base, "SkeletalMeshComponent", flag.name, flag.offset, flag.mask);
      o.ok = o.world_info >= 0 && o.time_seconds >= 0 && o.pawn_list >= 0 && o.next_pawn >= 0 &&
             o.all_components >= 0 && o.actor_render >= 0 && o.component_render >= 0 && o.primitive;
    }
    return o;
  }

  void MarkDrawn(uint8_t *base, const Offsets &o, uint32_t actor, uint32_t time)
  {
    if (!ao2::ue3::IsLive(base, actor))
    {
      return;
    }
    StoreU32(base, actor + uint32_t(o.actor_render), time);
    uint32_t data = LoadU32(base, actor + uint32_t(o.all_components));
    uint32_t count = LoadU32(base, actor + uint32_t(o.all_components) + 4);
    for (uint32_t i = 0; data && i < count && i < 256; ++i)
    {
      uint32_t component = LoadU32(base, data + i * 4);
      if (component && ao2::ue3::IsLive(base, component) && ao2::ue3::IsA(base, component, o.primitive))
      {
        StoreU32(base, component + uint32_t(o.component_render), time);
        if (o.logical_lod >= 0 && o.skeletal && ao2::ue3::IsA(base, component, o.skeletal))
        {
          uint32_t at = component + uint32_t(o.logical_lod);
          uint32_t level = LoadU32(base, at);
          auto it = g_lod_after_tick.find(component);
          g_lod_between += it != g_lod_after_tick.end() && it->second != level;
          StoreU32(base, at, 0);
          for (const auto &flag : o.flags)
          {
            if (flag.offset < 0 || !flag.mask)
              continue;
            const uint32_t flags_at = component + uint32_t(flag.offset);
            const uint32_t bits = LoadU32(base, flags_at);
            StoreU32(base, flags_at, flag.set ? bits | flag.mask : bits & ~flag.mask);
          }
          g_forced_meshes.push_back(component);
        }
      }
    }
  }
} // namespace

namespace ao2::coop
{
  void ForceRenderedBeforeWorldTick(uint8_t *base)
  {
    if (!REXCVAR_GET(ao2_coop_force_rendered) || !InNetworkGame(base))
    {
      g_lod_after_tick.clear();
      return;
    }
    const Offsets &o = Get(base);
    uint32_t controller = ao2::guest::LocalController(base);
    if (!o.ok || !ao2::ue3::IsLive(base, controller))
    {
      return;
    }
    uint32_t info = LoadU32(base, controller + uint32_t(o.world_info));
    if (!ao2::ue3::IsLive(base, info))
    {
      return;
    }
    uint32_t time = LoadU32(base, info + uint32_t(o.time_seconds));
    uint32_t pawn = LoadU32(base, info + uint32_t(o.pawn_list));
    g_forced_meshes.clear();
    for (int n = 0; pawn && n < 1024 && ao2::ue3::IsLive(base, pawn); ++n)
    {
      MarkDrawn(base, o, pawn, time);
      if (o.weapon >= 0)
      {
        uint32_t weapon = LoadU32(base, pawn + uint32_t(o.weapon));
        if (weapon)
        {
          MarkDrawn(base, o, weapon, time);
        }
      }
      pawn = LoadU32(base, pawn + uint32_t(o.next_pawn));
    }
  }

  void ForceRenderedAfterWorldTick(const uint8_t *base)
  {
    if (g_forced_meshes.empty())
    {
      return;
    }
    const Offsets &o = Get(base);
    g_lod_after_tick.clear();
    for (uint32_t mesh : g_forced_meshes)
    {
      uint32_t level = LoadU32(base, mesh + uint32_t(o.logical_lod));
      g_lod_in_tick += level != 0;
      g_lod_after_tick[mesh] = level;
    }
    g_meshes += uint32_t(g_forced_meshes.size());
    g_forced_meshes.clear();
    ++g_ticks;
    static FILE *log = ao2::OpenLogFile("render_sync.log");
    static auto last = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (log && now - last >= std::chrono::seconds(1))
    {
      std::fprintf(log, "ticks %u, meshes forced %u (%.1f a tick); LogicalLODLevel changed between ticks %u, in ticks %u\n",
                   g_ticks, g_meshes, g_ticks ? double(g_meshes) / g_ticks : 0.0, g_lod_between, g_lod_in_tick);
      std::fflush(log);
      g_ticks = g_meshes = g_lod_between = g_lod_in_tick = 0;
      last = now;
    }
  }
} // namespace ao2::coop

// TU3's view-based skeletal LOD calculation. Keep the visual result but
// prevent a camera-dependent write to the logical animation LOD of a pawn
// mesh already covered by ForceRenderedBeforeWorldTick.
extern "C" REX_FUNC(__imp__sub_82A3FF20);
extern "C" REX_FUNC(sub_82A3FF20)
{
  const uint32_t mesh = ctx.r3.u32;
  __imp__sub_82A3FF20(ctx, base);
  if (g_lod_after_tick.contains(mesh) && ao2::coop::InNetworkGame(base) &&
      REXCVAR_GET(ao2_coop_force_rendered))
  {
    constexpr uint32_t kLogicalLod = 1156; // the store in sub_82A3FF20
    StoreU32(base, mesh + kLogicalLod, 0);
  }
}
