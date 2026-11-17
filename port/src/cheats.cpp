// cheats.cpp - Debug cheats.
//
// God mode is Unreal Engine 3's own: Controller.bGodMode (a BoolProperty,
// found through its reflection data: +544, bit 0x40000000 in this build)
// makes Pawn.InGodMode() true, and the game's damage path then drops the
// damage. The flag is set on the local player's controller every frame, so it
// survives respawns and level loads; turned off, it is cleared once.
//
// Online co-op is a lockstep simulation (coop.h): damage ignored on one
// machine only would desync the game, so the cheat is off with a partner
// connected.
#include "cheats.h"

#include "coop.h"
#include "guest_call.h"
#include "ue3_reflect.h"

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(ao2_god_mode, false, "Cheats", "Debug: the player takes no damage (single player only)");
REXCVAR_DEFINE_BOOL(ao2_god_partner, false, "Cheats",
                    "Debug: with ao2_god_mode the AI partners take no damage either (test runs: nobody revives them)");
REXCVAR_DEFINE_BOOL(ao2_infinite_ammo, false, "Cheats",
                    "Debug: the player's guns do not run out (single player only)");

namespace
{
  using namespace ao2::guest;

  void SetFlag(uint8_t *base, uint32_t address, uint32_t mask, bool on)
  {
    uint32_t flags = LoadU32(base, address);
    uint32_t wanted = on ? flags | mask : flags & ~mask;
    if (wanted != flags)
    {
      StoreU32(base, address, wanted);
    }
  }

  // The gun in the player's hands stays full (AO2WeaponAmmoProvider.Data, a WeaponAmmo
  // struct: AmmoCount +4, MaxAmmoCount +8, ReserveAmmoCount +20, MaxReserveAmmoCount +24).
  void InfiniteAmmo(uint8_t *base, uint32_t controller)
  {
    constexpr uint32_t kControllerPawn = 528;
    constexpr uint32_t kCount = 4, kMaxCount = 8, kReserve = 20, kMaxReserve = 24;
    int32_t weapon_offset = ao2::ue3::PropertyOffset(base, "Pawn", "Weapon");
    int32_t ammo_offset = ao2::ue3::PropertyOffset(base, "AO2Weapon", "Ammo");
    int32_t data_offset = ao2::ue3::PropertyOffset(base, "AO2WeaponAmmoProvider", "Data");
    uint32_t weapon_class = ao2::ue3::FindClass(base, "AO2Weapon");
    uint32_t pawn = LoadU32(base, controller + kControllerPawn);
    if (weapon_offset < 0 || ammo_offset < 0 || data_offset < 0 || !weapon_class || !pawn || !ao2::ue3::IsLive(base, pawn))
    {
      return;
    }
    uint32_t weapon = LoadU32(base, pawn + uint32_t(weapon_offset));
    if (!weapon || !ao2::ue3::IsLive(base, weapon) || !ao2::ue3::IsA(base, weapon, weapon_class))
    {
      return;
    }
    uint32_t ammo = LoadU32(base, weapon + uint32_t(ammo_offset));
    if (ammo && ao2::ue3::IsLive(base, ammo))
    {
      uint32_t data = ammo + uint32_t(data_offset);
      StoreU32(base, data + kCount, LoadU32(base, data + kMaxCount));
      StoreU32(base, data + kReserve, LoadU32(base, data + kMaxReserve));
    }
  }


  // The level's AI partners (AO2Partner: the partner, JB): the same flag, found
  // through WorldInfo.PawnList.
  void GodPartners(uint8_t *base, uint32_t controller, uint32_t offset, uint32_t mask)
  {
    constexpr uint32_t kControllerPawn = 528, kActorWorldInfo = 152, kWorldPawnList = 928;
    constexpr uint32_t kPawnController = 540, kPawnNext = 544;
    uint32_t pawn = LoadU32(base, controller + kControllerPawn);
    uint32_t partner = ao2::ue3::FindClass(base, "AO2Partner");
    if (!pawn || !partner || !ao2::ue3::IsLive(base, pawn))
    {
      return;
    }
    uint32_t world = LoadU32(base, pawn + kActorWorldInfo);
    if (!world || !ao2::ue3::IsLive(base, world))
    {
      return;
    }
    uint32_t p = LoadU32(base, world + kWorldPawnList);
    for (int i = 0; p && i < 256; ++i, p = LoadU32(base, p + kPawnNext))
    {
      uint32_t other = LoadU32(base, p + kPawnController);
      if (other && ao2::ue3::IsLive(base, other) && ao2::ue3::IsA(base, other, partner))
      {
        SetFlag(base, other + offset, mask, true);
      }
    }
  }
} // namespace

namespace ao2::cheats
{
  void Tick(PPCContext &, uint8_t *base)
  {
    if (REXCVAR_GET(ao2_infinite_ammo) && !ao2::coop::InNetworkGame(base))
    {
      uint32_t player = LocalController(base);
      if (player && ao2::ue3::IsLive(base, player) &&
          ao2::ue3::IsA(base, player, ao2::ue3::FindClass(base, "Controller")))
      {
        InfiniteAmmo(base, player);
      }
    }
    // Whether ao2_god_mode set the flag (and it was not cleared since).
    static bool applied = false;
    bool wanted = REXCVAR_GET(ao2_god_mode) && !ao2::coop::InNetworkGame(base);
    if (!wanted && !applied)
    {
      return;
    }
    uint32_t controller = LocalController(base);
    int32_t offset = -1;
    uint32_t mask = 0;
    // The local player's pointer outlives its controller during a level
    // change: only a live Controller is written to.
    if (!controller || !ao2::ue3::BoolProperty(base, "Controller", "bGodMode", offset, mask) ||
        !ao2::ue3::IsLive(base, controller) ||
        !ao2::ue3::IsA(base, controller, ao2::ue3::FindClass(base, "Controller")))
    {
      return;
    }
    SetFlag(base, controller + uint32_t(offset), mask, wanted);
    applied = wanted;
    if (wanted && REXCVAR_GET(ao2_god_partner))
    {
      GodPartners(base, controller, uint32_t(offset), mask);
    }
  }
} // namespace ao2::cheats
