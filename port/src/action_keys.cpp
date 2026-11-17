// stores the key as its index in a table of 136 key FNames (0x83723310,
// pointers to the FNames; looked up by sub_82C5C540) and replays it on the
// next sync frame (sub_82C6FF88) - a name not in it was stored as -1 and the
// The events: the viewport's pad poll (sub_82CFCD78, r3 = the viewport; it
// turns each pad button into sub_82CFCB28 -> ViewportClient::InputKey) is
// not the engine's intentions (its table of them at 0x820A5DE8 has none), the
// (sub_82453AD8: the class at +1896, a request in +1892's bits 2-3;
// With ao2_weapon_keys_direct off (or online before the keys below are known)
// the key goes through the wheel instead: Y held until the wheel is open
// (ao2_weapon_wheel_ms), its D-pad direction added, then let go. While Y is
// held (Q: the wheel is open) and outside the game (menus) they are the D-pad.
// configuration was not mounted, the engine has not loaded it yet). A weapon
// asked for online travels in the lockstep frame record: a key event of
// NumPadOne / Two / Three (one per weapon class) goes into the gameplay
// viewport's InputKey, which records it like the pad's buttons; the record's
// replay (sub_82C6FF88, mouse_aim.cpp) on both machines takes it out of the
// record before the game's input sees it and asks for that weapon on the
// record player's controller on the same frame.
#include "ue3_reflect.h"

#include <windows.h>

#include <algorithm>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
                    "Weapon keys: switch to the weapon at once, without the weapon wheel (online co-op too: the "
                    "choice travels with the lockstep input)");
  constexpr uint32_t kKeyTable = 0x83723310;
  constexpr uint32_t kSetDesiredWeaponClass = 0x82453AD8; // AAO2PlayerController::SetDesiredWeaponClass
  // Online: the keys that carry a weapon class in the frame record (see the
  // top) - GNames index and key table index, UINT32_MAX while not known.
  constexpr const char *kWeaponKeyNames[3] = {"NumPadOne", "NumPadTwo", "NumPadThree"};
  std::atomic<uint32_t> g_weapon_key_name[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
  std::atomic<uint32_t> g_weapon_key_index[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
  constexpr uint32_t kGameplayInputAxis = 0x82BB3B38; // the gameplay viewport client's InputAxis (vtable +24)

  bool WeaponKeysKnown()
  {
    return std::all_of(std::begin(g_weapon_key_index), std::end(g_weapon_key_index),
                       [](const std::atomic<uint32_t> &i) { return i.load() != UINT32_MAX; });
  }
    bool direct = REXCVAR_GET(ao2_weapon_keys_direct) && (!ao2::coop::InNetworkGame(base) || WeaponKeysKnown());
                               [](const Action &a) { return a.key && a.name.load() == UINT32_MAX; }) ||
                   !WeaponKeysKnown();
      for (int w = 0; w < 3; ++w)
      {
        if (g_weapon_key_index[w].load() == UINT32_MAX && _stricmp(text.c_str(), kWeaponKeyNames[w]) == 0)
        {
          g_weapon_key_name[w].store(index);
          g_weapon_key_index[w].store(i);
        }
      }
    }
    static bool logged = false;
    if (!logged && WeaponKeysKnown())
    {
      logged = true;
      REXLOG_INFO("action_keys: online weapon keys at key table {} {} {}", g_weapon_key_index[0].load(),
                  g_weapon_key_index[1].load(), g_weapon_key_index[2].load());
  // A weapon asked for by its key: the controller's desired weapon class;
  // online its key event into the lockstep record (the replay asks for it).
  void SwitchWeapon(PPCContext &ctx, uint8_t *base, uint32_t viewport)
    if (weapon >= 0 && ao2::coop::InNetworkGame(base))
      uint32_t name = g_weapon_key_name[weapon].load();
      if (user < 4 && name != UINT32_MAX && vtable && ao2::guest::LoadU32(base, vtable + 24) == kGameplayInputAxis)
      {
        InputKey(ctx, base, viewport, user, name, kPressed);
        InputKey(ctx, base, viewport, user, name, kReleased);
      }
      else
      {
        g_desired_weapon = weapon; // the gameplay viewport's poll sends it
      }
      return;
    }
    SwitchWeapon(ctx, base, viewport);
    if (split || ao2::coop::InNetworkGame(base))

  bool UseKeyHeld()
  {
    return Focused() && KeysHeld(kUse) && !ao2::shooterkeys::MenuLayer();
  }

  // The record's key events: +72, 12 bytes each (key table index, event,
  // amount), count at +252.
  constexpr uint32_t kRecordKeys = 72, kRecordKeyCount = 252, kRecordKeyMax = 15;

  void BeforeReplay(uint8_t *base, uint32_t record, ReplayKeys &keys)
  {
    keys = ReplayKeys{};
    if (!WeaponKeysKnown())
    {
      return;
    }
    using ao2::guest::LoadU32;
    using ao2::guest::StoreU32;
    uint32_t count = std::min<uint32_t>(LoadU32(base, record + kRecordKeyCount), kRecordKeyMax);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
      uint32_t at = record + kRecordKeys + i * 12;
      uint32_t key = LoadU32(base, at), event = LoadU32(base, at + 4), amount = LoadU32(base, at + 8);
      int weapon = -1;
      for (int w = 0; w < 3; ++w)
      {
        if (key == g_weapon_key_index[w].load())
        {
          weapon = w;
        }
      }
      if (weapon >= 0)
      {
        if (!keys.changed)
        {
          std::memcpy(keys.saved, base + record + kRecordKeys, sizeof(keys.saved));
          keys.changed = true;
        }
        if (event == kPressed)
        {
          keys.weapon = weapon;
        }
        continue;
      }
      if (keys.changed)
      {
        uint32_t to = record + kRecordKeys + kept * 12;
        StoreU32(base, to, key);
        StoreU32(base, to + 4, event);
        StoreU32(base, to + 8, amount);
      }
      ++kept;
    }
    if (keys.changed)
    {
      StoreU32(base, record + kRecordKeyCount, kept);
    }
  }

  void AfterReplay(PPCContext &ctx, uint8_t *base, uint32_t record, uint32_t controller_id, const ReplayKeys &keys)
  {
    if (!keys.changed)
    {
      return;
    }
    // The record as it came (it may be replayed or sent again).
    std::memcpy(base + record + kRecordKeys, keys.saved, sizeof(keys.saved));
    uint32_t controller = keys.weapon >= 0 ? KeyboardController(base, controller_id) : 0;
    if (controller)
    {
      ao2::guest::Call(ctx, base, kSetDesiredWeaponClass, ao2::guest::ScratchStack(ctx), controller,
                       uint32_t(keys.weapon));
    }
  }
extern "C" REX_FUNC(__imp__sub_82CFCD78);
extern "C" REX_FUNC(sub_82CFCD78)
  __imp__sub_82CFCD78(ctx, base);
    // Online co-op: the mouse's turn into the lockstep record (mouse_aim.cpp).
    ao2::mouse::AfterPadPoll(ctx, base, viewport);
