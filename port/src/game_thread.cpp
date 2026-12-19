// game_thread.cpp - The port's once-a-frame work on the game thread.
//
// The frame limiter (sub_8276EB90) is called by the engine's main loop once a
// frame, between two ticks of the world: the place where the port's modules
// may call into the game (console commands, travel, cheats, the debug menu).
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <string>

#include "aspect_ratio.h"
#include "audio_settings.h"
#include "autopilot.h"
#include "cheats.h"
#include "cinematic_masks.h"
#include "console_cmd.h"
#include "coop.h"
#include "cutscene_skip.h"
#include "debug_menu.h"
#include "guest_call.h"
#include "menu_mouse.h"
#include "mp_mode.h"
#include "post_effects.h"
#include "ue3_reflect.h"

namespace
{
  // 05_map_plaza_SC keeps only 64x64 and smaller mips inline for the
  // carryable bomb. Ask UE3 to stream the rest from Textures.xxx even
  // when the moving mesh has no nearby static streaming instance.
  void KeepBombMipsResident(uint8_t *base)
  {
    using namespace ao2::ue3;
    using ao2::guest::LoadU32;
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next;
    static uint32_t cursor = 0;
    if (ao2::mp::IsVersus() || Clock::now() < next)
      return;

    // The plaza is a streamed sublevel. Check for newly loaded textures
    // in small batches on the game thread, without retaining UObject pointers.
    constexpr uint32_t kWorld = 0x837BCE50;
    uint32_t world = LoadU32(base, kWorld);
    if (!IsLive(base, world) || !ObjectName(base, LoadU32(base, world + 40)).starts_with("05_"))
    {
      cursor = 0;
      next = Clock::now() + std::chrono::seconds(1);
      return;
    }

    ScanScope scan;
    uint32_t texture_class = FindClass(base, "Texture2D");
    if (!texture_class)
    {
      next = Clock::now() + std::chrono::seconds(5);
      return;
    }
    uint32_t end = std::min(ObjectCount(base), cursor + 2048);
    for (; cursor < end; ++cursor)
    {
      uint32_t texture = ObjectAt(base, cursor);
      if (!IsLive(base, texture) || LoadU32(base, texture + 52) != texture_class)
        continue;
      auto name = ObjectName(base, texture);
      if (name != "P_mal_the_bomb_A1_d" && name != "P_mal_the_bomb_A1_n" &&
          name != "P_mal_the_bomb_A1_s" && name != "P_mal_the_bomb_A1_e")
        continue;
      int32_t offset;
      uint32_t mask;
      if (!BoolProperty(base, "Texture2D", "bGlobalForceMipLevelsToBeResident", offset, mask) ||
          !IsReadableRange(base, texture + offset, 4))
        continue;
      uint32_t flags = LoadU32(base, texture + offset);
      if (!(flags & mask))
      {
        ao2::guest::StoreU32(base, texture + offset, flags | mask);
        REXLOG_INFO("Chapter 5: requested full mip chain for {}", name);
      }
    }
    if (cursor >= ObjectCount(base))
    {
      cursor = 0;
      next = Clock::now() + std::chrono::seconds(2);
    }
  }
}

extern "C" REX_FUNC(__imp__sub_8276EB90);
extern "C" REX_FUNC(sub_8276EB90)
{
  ao2::coop::UpdateNetworkStats(base);
  ao2::aspect::Tick(ctx, base);
  ao2::menumouse::GameThreadTick();
  ao2::skip::GameThreadTick(ctx, base);
  ao2::masks::CinematicTick(ctx, base);
  ao2::console::Poll(ctx, base);
  ao2::cheats::Tick(ctx, base);
  ao2::autopilot::Tick(ctx, base);
  ao2::debug::GameThreadTick(ctx, base);
  ao2::audio::GameThreadTick(ctx, base);
  ao2::post::GameThreadTick(ctx, base);
  KeepBombMipsResident(base);
  __imp__sub_8276EB90(ctx, base);
}

// The checkpoint serializer adds floor(WorldInfo.TimeSeconds - baseline)
// to the campaign total it writes into the save. After a clock reset, count
// from the start of the new clock so the save cannot lose accumulated time.
extern "C" REX_FUNC(__imp__sub_832D8AC8);
extern "C" REX_FUNC(sub_832D8AC8)
{
  constexpr uint32_t kSavePlaytimeDelta = 0x82490EBC;
  if (ctx.lr == kSavePlaytimeDelta)
  {
    const uint32_t checkpoint_manager = ctx.r31.u32;
    constexpr uint32_t kPlaytime = 1060;
    if (ctx.f1.f64 < 0.0)
    {
      ctx.f1.f64 = std::max(0.0, ctx.f9.f64); // WorldInfo.TimeSeconds at this call site.
    }
    if (int32_t(ao2::guest::LoadU32(base, checkpoint_manager + kPlaytime)) < 0)
      ao2::guest::StoreU32(base, checkpoint_manager + kPlaytime, 0);
  }
  __imp__sub_832D8AC8(ctx, base);
}

// The chapter card normally appends the saved playtime to its GFx array.
// When the optional metadata is missing, it appends zero even though the
// checkpoint's independent playtime field is available from save version 9.
extern "C" REX_FUNC(__imp__sub_82B6C258);
extern "C" REX_FUNC(sub_82B6C258)
{
  constexpr uint32_t kAppendCheckpointPlaytimeFallback = 0x824E1468;
  if (ctx.lr == kAppendCheckpointPlaytimeFallback)
  {
    using ao2::guest::LoadU32;
    const uint32_t checkpoint = LoadU32(base, ctx.r1.u32 + 80);
    constexpr uint32_t kSaveVersion = 4, kSavedPlaytime = 504;
    if (checkpoint && int32_t(LoadU32(base, checkpoint + kSaveVersion)) >= 9 &&
        int32_t(LoadU32(base, checkpoint + kSavedPlaytime)) > 0)
    {
      ctx.r4.u64 = checkpoint + kSavedPlaytime;
    }
  }
  __imp__sub_82B6C258(ctx, base);
}
