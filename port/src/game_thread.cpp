// game_thread.cpp - The port's once-a-frame work on the game thread.
//
// The frame limiter (sub_8276EB90) is called by the engine's main loop once a
// frame, between two ticks of the world: the place where the port's modules
// may call into the game (console commands, travel, cheats, the debug menu).
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "audio_settings.h"
#include "autopilot.h"
#include "cheats.h"
#include "cinematic_masks.h"
#include "console_cmd.h"
#include "coop.h"
#include "cutscene_skip.h"
#include "debug_menu.h"
#include "menu_mouse.h"
#include "post_effects.h"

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
  __imp__sub_8276EB90(ctx, base);
}
