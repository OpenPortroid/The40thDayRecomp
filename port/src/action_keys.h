// action_keys.h - Keyboard keys for single parts of the pad's buttons (see action_keys.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace rex
{
  class Runtime;
}
namespace rex::ui
{
  class Window;
}

namespace ao2::actionkeys
{
  // Startup (before the game runs): mounts the input configuration with the
  // keys' inputs over the game's.
  void MountInputConfig(rex::Runtime *runtime);

  void MoveVersusMenu(PPCContext &ctx, uint8_t *base, uint32_t viewport, int steps);
  // Takes the keys from the window while it has focus.
  void Attach(rex::ui::Window *window);

  // XInputGetState hook (game thread), the keyboard's user with its pad's
  // `buttons`: pad buttons to add when split actions are disabled or for
  // weapon-wheel navigation.
  uint16_t PadExtra(const uint8_t *base, uint16_t buttons);

  // Fallback when split keys are disabled. The MP D-pad includes push-to-talk,
  // so never run the campaign's weapon wheel sequence there.
  uint16_t CombinedActionButtons();

  // The action key (E) is held in the game's window: a key event of its own,
  // no pad button (a route recording notes it as A).
  bool UseKeyHeld();
  bool SeparateCrouchHeld();

  // The HUD can show the dedicated feign-death bind once the game knows its input.
  bool FeignDeathAvailable();

  // Online co-op, a player's lockstep frame record replayed (sub_82C6FF88,
  // game thread): BeforeReplay takes the weapon keys' events out of it (the
  // game's input does not see them), AfterReplay puts the record back and asks
  // for the weapon on the record player's controller (controller_id).
  struct ReplayKeys
  {
    bool changed = false;
    int weapon = -1;
    uint8_t saved[184]; // the record's key events and their count (+72..+256)
  };
  void BeforeReplay(uint8_t *base, uint32_t record, ReplayKeys &keys);
  void AfterReplay(PPCContext &ctx, uint8_t *base, uint32_t record, uint32_t controller_id, const ReplayKeys &keys);
} // namespace ao2::actionkeys
