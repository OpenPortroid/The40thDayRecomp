// action_keys.cpp - Keyboard keys for single parts of the pad's buttons.
//
// On the pad A is the action, the roll, taking cover, vaulting and (held) the
// sprint: the game picks by context. The keyboard sends separate key events
// for use, roll / cover and sprint. The weapon keys pick a weapon directly
// or through the weapon wheel.
//
// The game does not read buttons directly: TCCore.TCPlayerInput maps inputs
// (ControlInputs: a name and the UE3 key that presses it, A_Cross =
// XboxTypeS_A) to intentions per control mode (ControlModes: Dash, Roll,
// SlideIntoCover, ContextSensitiveAction... each with the inputs that trigger
// it), all from AO3Input.ini in AO3Game\Config\Xenon\Cooked\coalesced.ini. A
// copy of that file with more inputs is mounted over the game's folder:
//  - Kb_Use (key Insert): the action - ContextSensitiveAction / Item1,
//    HandSlap, CancelGrenade;
//  - Kb_Roll (SpaceBar): Roll, Dodge, Vault, SlideIntoCover;
//  - Kb_Sprint (LeftShift): Dash;
//  - Kb_FeignDeath (NumPadNine): both feign-death intentions, without LB/RB;
//  - Kb_Thrust (NumPadEight) and Kb_Reverse (NumPadSeven): a vehicle's
//    Vehicle_Thrust / Vehicle_ReverseTrust (RT / LT on the pad: the mouse
//    buttons on the keyboard), so W and S drive. They have no pad button of
//    their own: where they cannot be keys (online co-op) the mouse buttons
//    still drive.
// Each of those intentions keeps its pad input, so the pad is as it was. The
// menus (GFx) take Insert and SpaceBar as A (GFxUI.KeyMap). AO3Game.ini gets
// two values: DashInputTimeRequired (how long the sprint's input is held
// before the sprint starts: 0.5 s; ao2_dash_hold_time) and
// bUseHoldButtonPartnerPIPMode (the partner's camera only while its button is
// held; false = a press turns it on and off: ao2_partner_camera_toggle). The
// file's size is in Xbox360TOC.txt and the engine reads that many bytes: the
// editor's key bindings (AO3EditorKeyBindings.ini, never read by the game)
// give up the bytes the new lines take.
//
// The keys become key events of those names. They must be keys the engine
// knows: every InputKey goes through the frame sync's input recorder, which
// stores the key as its index in a table of 136 key FNames (0x83723310,
// pointers to the FNames; looked up by sub_82C5C540) and replays it on the
// next sync frame (sub_82C6FF88) - a name not in it was stored as -1 and the
// replay crashed. The ones used are bound to nothing in [Engine.PlayerInput];
// a key not found in the table is never sent (its key presses the pad button
// instead).
//
// The events: the viewport's pad poll (sub_82CFCD78, r3 = the viewport; it
// turns each pad button into sub_82CFCB28 -> ViewportClient::InputKey) is
// followed by InputKey(viewport, controller, key, event, amount, bGamepad)
// for the keys, on the game thread ([viewport + 52] = the viewport client,
// vtable +16; the FName goes in one 64-bit register: index, number). As for
// a pad button, a held key repeats (IE_Repeat) after the engine's
// InitialButtonRepeatDelay, then every ButtonRepeatDelay ([viewport + 132]
// +68 / +72): the game's held intentions (the sprint) stopped without them.
//
// The weapon keys: AO3Input.ini's WeapSelectPrimary / Secondary / Special are
// not the engine's intentions (its table of them at 0x820A5DE8 has none), the
// weapon wheel picks a weapon. A weapon key pressed in the game asks for its
// weapon as the wheel's script does, AO2PlayerController.SetDesiredWeaponClass
// (sub_82453AD8: the class at +1896, a request in +1892's bits 2-3;
// EInventoryWeaponClass: 0 primary, 1 secondary, 2 special), and the
// character's states switch to it (Action_SwitchToWeaponClass) - no wheel.
// With ao2_weapon_keys_direct off (or online before the keys below are known)
// the key goes through the wheel instead: Y held until the wheel is open
// (ao2_weapon_wheel_ms), its D-pad direction added, then let go. While Y is
// held (Q: the wheel is open) and outside the game (menus) they are the D-pad.
//
// Online co-op is a lockstep simulation (coop.h). Use, roll / cover,
// sprint and feign death send their key events through the gameplay
// viewport's frame recorder. Both peers replay them using the same mounted
// input configuration. A weapon
// asked for online travels in the lockstep frame record: a key event of
// NumPadOne / Two / Three (one per weapon class) goes into the gameplay
// viewport's InputKey, which records it like the pad's buttons; the record's
// replay (sub_82C6FF88, mouse_aim.cpp) on both machines takes it out of the
// record before the game's input sees it and asks for that weapon on the
// record player's controller on the same frame.
#include "action_keys.h"
#include "campaign_checkpoints.h"
#include "mp_mode.h"
#include "../mp/src/mp_mouse.h"
#include "../mp/src/mp_ui.h"
#include "steam_net.h"

#include "aspect_ratio.h"
#include "coop.h"
#include "gfx_input_lock.h"
#include "guest_call.h"
#include "mouse_aim.h"
#include "menu_mouse.h"
#include "perf_host.h"
#include "shooter_keys.h"
#include "ue3_reflect.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/window.h>

REXCVAR_DEFINE_BOOL(ao2_split_a, true, "Input",
                    "Keyboard: separate keys for the action, the roll / cover, the sprint and the weapons (on A "
                    "and the D-pad on the pad)");
REXCVAR_DEFINE_STRING(ao2_key_action, "E", "Input",
                      "Keyboard: the action (A's use, pick up, open...); comma-separated keys, none = nothing");
REXCVAR_DEFINE_STRING(ao2_key_roll, "Space", "Input", "Keyboard: roll / take cover / vault (A)");
REXCVAR_DEFINE_STRING(ao2_key_sprint, "Shift", "Input", "Keyboard: hold to sprint");
REXCVAR_DEFINE_STRING(ao2_key_feign_death, "H", "Input", "Keyboard: feign death (LB + RB on the pad)");
REXCVAR_DEFINE_STRING(ao2_key_thrust, "W", "Input", "Keyboard: a vehicle's throttle (RT)");
REXCVAR_DEFINE_STRING(ao2_key_reverse, "S", "Input", "Keyboard: a vehicle's brake / reverse (LT)");
REXCVAR_DEFINE_STRING(ao2_key_weapon1, "1", "Input",
                      "Keyboard: primary weapon (with Y held: D-pad up)");
REXCVAR_DEFINE_STRING(ao2_key_weapon2, "2", "Input",
                      "Keyboard: secondary weapon (with Y held: D-pad left)");
REXCVAR_DEFINE_STRING(ao2_key_weapon3, "3", "Input",
                      "Keyboard: special weapon (with Y held: D-pad right)");
REXCVAR_DEFINE_BOOL(ao2_weapon_keys_direct, true, "Input",
                    "Weapon keys: switch to the weapon at once, without the weapon wheel (online co-op too: the "
                    "choice travels with the lockstep input)");
REXCVAR_DEFINE_INT32(ao2_weapon_wheel_ms, 250, "Input",
                     "Weapon keys through the wheel: milliseconds Y is held to open it before the weapon's direction "
                     "(shorter: Y is a tap, the next gun)")
    .range(50, 2000);
REXCVAR_DEFINE_DOUBLE(ao2_dash_hold_time, 0.25, "Input",
                      "Seconds the sprint's input (A, the sprint key) is held before the sprint starts (the game's "
                      "DashInputTimeRequired: 0.5); A pressed shorter rolls")
    .range(0.0, 2.0);
REXCVAR_DEFINE_BOOL(ao2_partner_camera_toggle, true, "Input",
                    "The partner's camera (D-pad down) turns on and off with a press instead of showing only while "
                    "held");

namespace
{
  namespace fs = std::filesystem;
  using clock = std::chrono::steady_clock;

  constexpr const char *kCookedDir = "\\AO3Game\\Config\\Xenon\\Cooked";
  constexpr uint16_t kPadUp = 0x0001, kPadLeft = 0x0004, kPadRight = 0x0008, kPadA = 0x1000, kPadY = 0x8000;
  // The input recorder's keys: pointers to their FNames.
  constexpr uint32_t kKeyTable = 0x83723310;
  constexpr uint32_t kKeyCount = 136;

  struct Action
  {
    const char *input;  // TCPlayerInput input name
    const char *key;    // the key event's name
    uint16_t pad;       // the pad button it is part of (pressed where it cannot be a key)
    bool weapon = false;    // a weapon key (the wheel; no key event)
    std::string keys;   // the setting `combos` were parsed from
    std::vector<std::vector<int>> combos;
    std::atomic<uint32_t> name{UINT32_MAX}; // GNames index of `key` (UINT32_MAX: not known)
    bool down = false;
    bool blocked = false; // held in a menu: nothing until let go
    uint32_t user = 0;
    clock::time_point next_repeat;
  };

  enum
  {
    kUse,
    kRoll,
    kSprint,
    kCrouch,
    kThrust,
    kReverse,
    kFeignDeath,
    kWeapon1,
    kWeapon2,
    kWeapon3,
    kCount
  };

  Action g_actions[kCount] = {
      {"Kb_Use", "Insert", kPadA},
      {"Kb_Roll", "SpaceBar", kPadA},
      {"Kb_Sprint", "LeftShift", kPadA},
      {"Kb_Crouch", "Semicolon", 0},
      {"Kb_Thrust", "NumPadEight", 0},
      {"Kb_Reverse", "NumPadSeven", 0},
      {"Kb_FeignDeath", "NumPadNine", 0},
      {nullptr, nullptr, kPadUp, true},
      {nullptr, nullptr, kPadLeft, true},
      {nullptr, nullptr, kPadRight, true},
  };
  std::atomic<bool> g_mounted{false};
  HWND g_hwnd = nullptr;
  clock::time_point g_next_lookup;
  // Y held on the keyboard's pad (the weapon wheel): the weapon keys are the
  // D-pad. Game thread.
  bool g_y_held = false;
  // A weapon key's trip through the wheel (game thread): its direction (0 =
  // none) and when it started.
  uint16_t g_wheel_dir = 0;
  clock::time_point g_wheel_start;
  bool g_weapon_down[3] = {};
  // A weapon asked for without the wheel (game thread): its EInventoryWeaponClass,
  // -1 none; Poll passes it on.
  int g_desired_weapon = -1;
  constexpr uint32_t kSetDesiredWeaponClass = 0x82453AD8; // AAO2PlayerController::SetDesiredWeaponClass
  // Online: the keys that carry a weapon class in the frame record (see the
  // top) - GNames index and key table index, UINT32_MAX while not known.
  constexpr const char *kWeaponKeyNames[3] = {"NumPadOne", "NumPadTwo", "NumPadThree"};
  std::atomic<uint32_t> g_weapon_key_name[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
  std::atomic<uint32_t> g_weapon_key_index[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
  constexpr uint32_t kGameplayInputAxis = 0x82BB3B38; // the gameplay viewport client's InputAxis (vtable +24)

  ao2::checkpoints::StoryVotes g_story_votes;

  bool WeaponKeysKnown()
  {
    return std::all_of(std::begin(g_weapon_key_index), std::end(g_weapon_key_index),
                       [](const std::atomic<uint32_t> &i) { return i.load() != UINT32_MAX; });
  }

  std::string Keys(int action)
  {
    switch (action)
    {
    case kUse:
      return REXCVAR_GET(ao2_key_action);
    case kRoll:
      return REXCVAR_GET(ao2_key_roll);
    case kSprint:
      return REXCVAR_GET(ao2_key_sprint);
    case kCrouch:
      return rex::cvar::GetFlagByName("keybind_lstick_press");
    case kThrust:
      return REXCVAR_GET(ao2_key_thrust);
    case kReverse:
      return REXCVAR_GET(ao2_key_reverse);
    case kFeignDeath:
      return REXCVAR_GET(ao2_key_feign_death);
    case kWeapon1:
      return REXCVAR_GET(ao2_key_weapon1);
    case kWeapon2:
      return REXCVAR_GET(ao2_key_weapon2);
    default:
      return REXCVAR_GET(ao2_key_weapon3);
    }
  }

  std::string Trim(std::string s)
  {
    s.erase(0, s.find_first_not_of(" \t"));
    s.erase(s.find_last_not_of(" \t") + 1);
    return s;
  }

  std::vector<std::string> Split(const std::string &s, char sep)
  {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size())
    {
      size_t end = s.find(sep, start);
      if (end == std::string::npos)
      {
        end = s.size();
      }
      std::string t = Trim(s.substr(start, end - start));
      if (!t.empty())
      {
        out.push_back(t);
      }
      start = end + 1;
    }
    return out;
  }

  // "E, Shift+Q" -> {{E}, {Shift, Q}} (virtual key codes); unknown keys drop
  // their combination.
  void Parse(Action &a, const std::string &keys)
  {
    a.keys = keys;
    a.combos.clear();
    for (const std::string &token : Split(keys, ','))
    {
      if (_stricmp(token.c_str(), "none") == 0)
      {
        continue;
      }
      std::vector<int> combo;
      for (const std::string &part : Split(token, '+'))
      {
        int vk = int(rex::ui::ParseVirtualKey(part));
        if (vk <= 0 || vk > 0xFF)
        {
          combo.clear();
          break;
        }
        combo.push_back(vk);
      }
      if (!combo.empty())
      {
        a.combos.push_back(std::move(combo));
      }
    }
  }

  bool Focused()
  {
    return g_hwnd && GetForegroundWindow() == g_hwnd;
  }

  bool KeysHeld(int action)
  {
    Action &a = g_actions[action];
    std::string keys = Keys(action);
    if (keys != a.keys)
    {
      Parse(a, keys);
    }
    for (const auto &combo : a.combos)
    {
      if (std::all_of(combo.begin(), combo.end(), [](int vk) { return ao2::menu::KeyHeld(vk); }))
      {
        return true;
      }
    }
    return false;
  }

  // While the menus' keys are the keyboard's (shooter_keys.cpp) the action
  // keys are none of these; one held then stays nothing until let go (the
  // Space that confirmed the pause menu's Resume does not also roll).
  bool Held(int action)
  {
    Action &a = g_actions[action];
    bool held = KeysHeld(action);
    if (ao2::shooterkeys::MenuLayer())
    {
      a.blocked = a.blocked || held;
      return false;
    }
    a.blocked = a.blocked && held;
    return held && !a.blocked;
  }

  // The keys can be key events of their own (else their pad buttons).
  bool SplitEnabled()
  {
    return REXCVAR_GET(ao2_split_a) && g_mounted.load();
  }

  bool UsesKeyOnline(int action)
  {
    return action == kUse || action == kRoll || action == kSprint || action == kFeignDeath || action == kCrouch;
  }

  // A weapon key is the D-pad with the weapon wheel open (Y held) and outside
  // the game (menus, cutscenes).
  bool WeaponIsPad()
  {
    return g_y_held || !ao2::mouse::PlayerInControl();
  }

  // The weapon keys (game thread): a key press asks for its weapon (Poll), or
  // starts the wheel's trip - Y until the wheel is open, then Y and the
  // direction for 60 ms, then Y alone for 30 ms.
  uint16_t WeaponWheel(const uint8_t *base, bool focused)
  {
    bool direct = REXCVAR_GET(ao2_weapon_keys_direct) && (!ao2::coop::InNetworkGame(base) || WeaponKeysKnown());
    uint16_t extra = 0;
    for (int i = 0; i < 3; ++i)
    {
      bool held = focused && Held(kWeapon1 + i);
      bool pressed = held && !g_weapon_down[i];
      g_weapon_down[i] = held;
      if (WeaponIsPad() && g_wheel_dir == 0)
      {
        if (held)
        {
          extra |= g_actions[kWeapon1 + i].pad;
        }
      }
      else if (pressed && direct)
      {
        g_desired_weapon = i;
      }
      else if (pressed && g_wheel_dir == 0)
      {
        g_wheel_dir = g_actions[kWeapon1 + i].pad;
        g_wheel_start = clock::now();
      }
    }
    if (g_wheel_dir)
    {
      auto open = std::chrono::milliseconds(REXCVAR_GET(ao2_weapon_wheel_ms));
      auto t = clock::now() - g_wheel_start;
      if (t < open + std::chrono::milliseconds(90))
      {
        extra |= kPadY;
        if (t >= open && t < open + std::chrono::milliseconds(60))
        {
          extra |= g_wheel_dir;
        }
      }
      else
      {
        g_wheel_dir = 0;
      }
    }
    return extra;
  }

  // ------------------------------------------------------------ Configuration

  struct Entry
  {
    int32_t length; // with the terminating zero; negative = UTF-16 characters
    std::string bytes;
  };

  bool ReadCoalesced(const std::string &data, std::vector<Entry> &entries)
  {
    auto load = [&](size_t at) {
      uint32_t v;
      std::memcpy(&v, data.data() + at, 4);
      return std::byteswap(v);
    };
    if (data.size() < 4)
    {
      return false;
    }
    uint32_t count = load(0);
    size_t at = 4;
    for (uint32_t i = 0; i < count; ++i)
    {
      if (at + 4 > data.size())
      {
        return false;
      }
      int32_t length = int32_t(load(at));
      size_t bytes = length >= 0 ? size_t(length) : size_t(-int64_t(length)) * 2;
      if (at + 4 + bytes > data.size())
      {
        return false;
      }
      entries.push_back({length, data.substr(at + 4, bytes)});
      at += 4 + bytes;
    }
    return at == data.size() && count % 2 == 0;
  }

  std::string WriteCoalesced(const std::vector<Entry> &entries)
  {
    std::string out;
    auto store = [&](uint32_t v) {
      v = std::byteswap(v);
      out.append(reinterpret_cast<const char *>(&v), 4);
    };
    store(uint32_t(entries.size()));
    for (const Entry &e : entries)
    {
      store(uint32_t(e.length));
      out += e.bytes;
    }
    return out;
  }

  bool EndsWith(const std::string &s, const char *tail)
  {
    size_t n = std::strlen(tail);
    return s.size() >= n && _stricmp(s.c_str() + s.size() - n, tail) == 0;
  }

  // The text of an ANSI entry (without its zero).
  std::string Text(const Entry &e)
  {
    return e.length > 0 ? e.bytes.substr(0, e.bytes.size() - 1) : std::string();
  }
  void SetText(Entry &e, const std::string &text)
  {
    e.bytes = text + '\0';
    e.length = int32_t(e.bytes.size());
  }

  // The keyboard input an intention also takes, nullptr for none.
  const char *ExtraInput(const std::string &name, const std::string &inputs)
  {
    if (name == "TieDown" || name == "HostageLock_GoDown")
    {
      return g_actions[kUse].input;
    }
    if (inputs.find("\"LeftStick\"") != std::string::npos)
      return g_actions[kCrouch].input;
    if (name == "Dash")
    {
      return g_actions[kSprint].input;
    }
    if (name == "Vehicle_Thrust")
    {
      return g_actions[kThrust].input;
    }
    if (name == "Vehicle_ReverseTrust")
    {
      return g_actions[kReverse].input;
    }
    // Both intents are needed, without invoking the shoulder buttons themselves.
    if (name == "FeighDeath_B1" || name == "FeighDeath_B2")
    {
      return g_actions[kFeignDeath].input;
    }
    if (inputs.find("\"A_Cross\"") == std::string::npos || name == "A_Cross")
    {
      return nullptr;
    }
    if (name == "Roll" || name == "Dodge" || name == "Vault" || name == "SlideIntoCover")
    {
      return g_actions[kRoll].input;
    }
    return g_actions[kUse].input;
  }

  // AO3Input.ini with the keys' inputs; "" when it is not the expected file.
  std::string PatchInput(const std::string &ini)
  {
    std::string text = ini;
    const std::string select = "ControlInputs=(Name=\"Select\",";
    size_t at = text.find(select);
    size_t eol = at == std::string::npos ? at : text.find("\r\n", at);
    if (eol == std::string::npos)
    {
      return {};
    }
    std::string inputs;
    for (const Action &a : g_actions)
    {
      if (!a.input)
      {
        continue;
      }
      inputs += std::string("\r\nControlInputs=(Name=\"") + a.input + "\",Key=\"" + a.key + "\")";
    }
    text.insert(eol, inputs);

    static const std::regex intention(R"re(\(Name="(\w+)",Inputs=\(([^)]*)\)\))re");
    std::string out;
    out.reserve(text.size() + 1024);
    auto last = text.cbegin();
    int changed = 0;
    for (std::sregex_iterator it(text.begin(), text.end(), intention), end; it != end; ++it)
    {
      const std::smatch &m = *it;
      std::string name = m[1].str(), list = m[2].str();
      const char *extra = ExtraInput(name, list);
      out.append(last, m[0].first);
      if (extra)
      {
        out += "(Name=\"" + name + "\",Inputs=(" + list + ",\"" + extra + "\"";
        out += "))";
        ++changed;
      }
      else
      {
        out.append(m[0].first, m[0].second);
      }
      last = m[0].second;
    }
    out.append(last, text.cend());
    if (changed == 0)
    {
      return {};
    }

    // The menus: the action and the roll keys confirm, as A.
    const std::string gfx_a = "\r\nXboxTypeS_A=A\r\n";
    at = out.find(gfx_a);
    if (at != std::string::npos)
    {
      out.insert(at + gfx_a.size(), std::string(g_actions[kUse].key) + "=A\r\n" + g_actions[kRoll].key + "=A\r\n");
    }
    return out;
  }

  // AO3Game.ini: the sprint's hold time and the partner camera's mode.
  std::string PatchGame(const std::string &ini)
  {
    char hold[32];
    std::snprintf(hold, sizeof(hold), "DashInputTimeRequired=%.2f", REXCVAR_GET(ao2_dash_hold_time));
    std::string out = std::regex_replace(ini, std::regex("DashInputTimeRequired=[^\r\n]*"), hold);
    if (REXCVAR_GET(ao2_partner_camera_toggle))
    {
      out = std::regex_replace(out, std::regex("bUseHoldButtonPartnerPIPMode=true"),
                               "bUseHoldButtonPartnerPIPMode=false");
    }
    return out;
  }

  // The patched coalesced.ini (the same size), "" when it cannot be made.
  std::string PatchCoalesced(const std::string &data)
  {
    std::vector<Entry> entries;
    if (!ReadCoalesced(data, entries))
    {
      REXLOG_WARN("action_keys: coalesced.ini not understood");
      return {};
    }
    Entry *slack = nullptr;
    int patched = 0;
    for (size_t i = 0; i + 1 < entries.size(); i += 2)
    {
      std::string name = Text(entries[i]);
      if (entries[i + 1].length <= 0)
      {
        continue;
      }
      if (EndsWith(name, ao2::mp::IsVersus() ? "\\AO3MPEditorKeyBindings.ini" : "\\AO3EditorKeyBindings.ini"))
      {
        slack = &entries[i + 1];
      }
      if (EndsWith(name, ao2::mp::IsVersus() ? "AO3MPInput.ini" : "AO3Input.ini"))
      {
        std::string ini = PatchInput(Text(entries[i + 1]));
        if (ini.empty())
        {
          REXLOG_WARN("action_keys: {} not understood", name);
          return {};
        }
        SetText(entries[i + 1], ini);
        ++patched;
      }
      if (EndsWith(name, ao2::mp::IsVersus() ? "AO3MPGame.ini" : "AO3Game.ini"))
      {
        SetText(entries[i + 1], PatchGame(Text(entries[i + 1])));
      }
    }
    if (!patched || !slack)
    {
      REXLOG_WARN("action_keys: coalesced.ini has no input configuration");
      return {};
    }
    // Same size as Xbox360TOC.txt says: the editor's file gives up the bytes
    // (or gets empty lines).
    int64_t grow = int64_t(WriteCoalesced(entries).size()) - int64_t(data.size());
    std::string text = Text(*slack);
    if (grow > int64_t(text.size()))
    {
      REXLOG_WARN("action_keys: no room for the input configuration ({} bytes)", grow);
      return {};
    }
    text = grow >= 0 ? text.substr(0, text.size() - size_t(grow)) : text + std::string(size_t(-grow), '\n');
    SetText(*slack, text);
    std::string out = WriteCoalesced(entries);
    return out.size() == data.size() ? out : std::string();
  }

  bool ReadFile(const fs::path &path, std::string &data)
  {
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
      return false;
    }
    data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
  }

  // ------------------------------------------------------------ Key events

  enum InputEvent : uint32_t
  {
    kPressed = 0,
    kReleased = 1,
    kRepeat = 2,
  };

  // ViewportClient::InputKey(viewport, controller, key, event, amount, bGamepad).
  void InputKey(PPCContext &ctx, uint8_t *base, uint32_t viewport, uint32_t user, uint32_t name, InputEvent event)
  {
    uint32_t client = ao2::guest::LoadU32(base, viewport + 52);
    uint32_t vtable = client ? ao2::guest::LoadU32(base, client) : 0;
    uint32_t fn = vtable ? ao2::guest::LoadU32(base, vtable + 16) : 0;
    if (!fn)
    {
      return;
    }
    PPCContext saved = ctx;
    ctx.r1.u64 = ao2::guest::ScratchStack(ctx);
    ctx.r3.u64 = client;
    ctx.r4.u64 = viewport;
    ctx.r5.u64 = user;
    ctx.r6.u64 = uint64_t(name) << 32; // FName: index, number 0
    ctx.r7.u64 = event;
    ctx.r8.u64 = 0; // (the float's slot)
    ctx.r9.u64 = 0; // bGamepad
    ctx.f1.f64 = event == kReleased ? 0.0 : 1.0;
    rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
    ctx = saved;
  }

  // TCPlayerInput keeps each control input's key, amount and change frame
  // in a 28-byte entry. These values already include the replayed input in co-op.
  uint32_t ControlInputForKey(const uint8_t *base, uint32_t input, uint32_t key)
  {
    if (key == UINT32_MAX)
      return 0;
    using ao2::guest::LoadU32;
    uint32_t entries = LoadU32(base, input + 204);
    uint32_t count = LoadU32(base, input + 208);
    for (uint32_t i = 0; entries && i < count; ++i)
    {
      uint32_t entry = entries + i * 28;
      if (LoadU32(base, entry + 8) == key && LoadU32(base, entry + 12) == 0)
        return entry;
    }
    return 0;
  }

  // The engine's button repeat delays (seconds), 0.2 / 0.1 when unreadable.
  void RepeatDelays(const uint8_t *base, uint32_t viewport, double &initial, double &repeat)
  {
    initial = 0.2;
    repeat = 0.1;
    uint32_t input = ao2::guest::LoadU32(base, viewport + 132);
    if (input < 0x40000000 || input >= 0x90000000 || (input & 3))
    {
      return;
    }
    float a = std::bit_cast<float>(ao2::guest::LoadU32(base, input + 68));
    float b = std::bit_cast<float>(ao2::guest::LoadU32(base, input + 72));
    if (a > 0.01f && a < 2.0f && b > 0.01f && b < 2.0f)
    {
      initial = a;
      repeat = b;
    }
  }

  // The keys' FNames, from the input recorder's table (see the top).
  void LookUpNames(const uint8_t *base)
  {
    bool missing = std::any_of(std::begin(g_actions), std::end(g_actions),
                               [](const Action &a) { return a.key && a.name.load() == UINT32_MAX; }) ||
                   !WeaponKeysKnown();
    if (!missing || clock::now() < g_next_lookup)
    {
      return;
    }
    g_next_lookup = clock::now() + std::chrono::seconds(2);
    for (uint32_t i = 0; i < kKeyCount; ++i)
    {
      uint32_t fname = ao2::guest::LoadU32(base, kKeyTable + i * 4);
      if (fname < 0x82000000 || fname >= 0x84000000)
      {
        continue;
      }
      uint32_t index = ao2::guest::LoadU32(base, fname);
      std::string text = ao2::ue3::Name(base, index);
      for (Action &a : g_actions)
      {
        if (a.key && a.name.load() == UINT32_MAX && _stricmp(text.c_str(), a.key) == 0)
        {
          a.name.store(index);
        }
      }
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
    }
  }

  // The keyboard player's AO2PlayerController (GEngine's local players: +820,
  // count +824; LocalPlayer +96 its ControllerId, +64 its controller), 0 if none.
  uint32_t KeyboardController(const uint8_t *base, uint32_t user)
  {
    using ao2::guest::LoadU32;
    static uint32_t cls = 0;
    if (!cls)
    {
      cls = ao2::ue3::FindClass(base, "AO2PlayerController");
    }
    uint32_t engine = LoadU32(base, ao2::guest::kEngine);
    uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
    int32_t count = players ? std::min(int32_t(LoadU32(base, engine + 824)), 4) : 0;
    for (int32_t i = 0; i < count; ++i)
    {
      uint32_t player = LoadU32(base, players + i * 4);
      if (player && LoadU32(base, player + 96) == user)
      {
        uint32_t controller = LoadU32(base, player + 64);
        // During a level change the local player's +64 can be a stale pointer.
        return cls && controller && ao2::ue3::IsLive(base, controller) && ao2::ue3::IsA(base, controller, cls)
                   ? controller
                   : 0;
      }
    }
    return 0;
  }

  bool IsGameplayViewport(const uint8_t *base, uint32_t viewport)
  {
    using ao2::guest::LoadU32;
    uint32_t client = LoadU32(base, viewport + 52);
    uint32_t vtable = client ? LoadU32(base, client) : 0;
    return vtable && LoadU32(base, vtable + 24) == kGameplayInputAxis;
  }

  // A weapon asked for by its key: the controller's desired weapon class;
  // online its key event into the lockstep record (the replay asks for it).
  void SwitchWeapon(PPCContext &ctx, uint8_t *base, uint32_t viewport)
  {
    int weapon = std::exchange(g_desired_weapon, -1);
    uint32_t user = ao2::mouse::KeyboardUser();
    if (weapon >= 0 && ao2::coop::InNetworkGame(base))
    {
      uint32_t name = g_weapon_key_name[weapon].load();
      if (user < 4 && name != UINT32_MAX && IsGameplayViewport(base, viewport))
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
    uint32_t controller = weapon >= 0 && user < 4 ? KeyboardController(base, user) : 0;
    if (controller)
    {
      ao2::guest::Call(ctx, base, kSetDesiredWeaponClass, ao2::guest::ScratchStack(ctx), controller, uint32_t(weapon));
    }
  }

  // MP has no campaign frame recorder. Resolve the names registered by
  // AO3MPInput and the viewport directly from TU3 FName::Names.
  std::atomic<uint32_t> mpDash{UINT32_MAX};
  uint32_t mpDirections[2]{};
  void LookupVersusKeys(uint8_t *base)
  {
    static uint32_t scanned = 0;
    if (mpDash != UINT32_MAX && mpDirections[0] && mpDirections[1] && g_actions[kUse].name != UINT32_MAX &&
        g_actions[kRoll].name != UINT32_MAX && g_actions[kSprint].name != UINT32_MAX) return;
    uint32_t count = ao2::guest::LoadU32(base, 0x83A91FA8);
    if (count <= scanned || count > 0x100000 || !ao2::ue3::GNames(base)) return;
    ao2::ue3::ScanScope scan;
    for (; scanned < count; ++scanned)
    {
      auto name = ao2::ue3::Name(base, scanned);
      if (!_stricmp(name.c_str(), "Dash")) mpDash = scanned;
      if (!_stricmp(name.c_str(), "XboxTypeS_DPad_Up")) mpDirections[0] = scanned;
      if (!_stricmp(name.c_str(), "XboxTypeS_DPad_Down")) mpDirections[1] = scanned;
      for (int i = kUse; i <= kSprint; ++i)
        if (!_stricmp(name.c_str(), g_actions[i].key)) g_actions[i].name = scanned;
    }
  }

  void VersusWeapon(uint8_t *base, PPCContext &ctx, bool active)
  {
    using namespace ao2::ue3;
    for (int i = 0; i < 3; ++i)
    {
      Action &key = g_actions[kWeapon1 + i];
      bool pressed = KeysHeld(kWeapon1 + i);
      if (!std::exchange(key.down, pressed) && pressed && active)
      {
        auto controller = mp_mouse::LocalController();
        if (!controller || !IsLive(base, controller)) continue;
        // TU3 execSelectWeaponClass (824A2448) forwards the byte to the pawn.
        auto pawn = ao2::guest::LoadU32(base, controller + 0x610);
        static uint32_t cls = 0;
        if (!cls) cls = FindClass(base, "AO3MPPawn");
        if (pawn && cls && IsLive(base, pawn) && IsA(base, pawn, cls))
        {
          // MP reserves slot 0 for a pickup (82EA5EA0). The regular
          // loadout starts at 1. Check occupancy like CycleWeapon (82EA6010).
          const uint32_t slot = uint32_t(i) + 1;
          if (ao2::guest::LoadU32(base, pawn + 6056 + slot * 4))
            ao2::guest::Call(ctx, base, 0x8249C6B8, ao2::guest::ScratchStack(ctx), pawn, slot, 0);
        }
      }
    }
  }

  // The keys' events after the viewport's pad poll (game thread).
  void Poll(PPCContext &ctx, uint8_t *base, uint32_t viewport, bool mp = false)
  {
    if (!mp) SwitchWeapon(ctx, base, viewport);
    bool online = !mp && ao2::coop::InNetworkGame(base);
    bool split = SplitEnabled();
    if (mp) LookupVersusKeys(base);
    else if (split || online)
    {
      LookUpNames(base);
    }
    uint32_t user = mp ? 0 : ao2::mouse::KeyboardUser();
    bool active = user < 4 && Focused();
    if (mp)
    {
      active = active && rex::cvar::Query<bool>("mnk_mode") && !ao2::menu::IsOpen() &&
               !mp_ui::MenuVisible() && !ao2::steam::OverlayBlocksInput();
      VersusWeapon(base, ctx, active);
    }
    bool keys = split && active;
    bool online_gameplay = online && IsGameplayViewport(base, viewport);
    double initial, repeat;
    RepeatDelays(base, viewport, initial, repeat);
    auto now = clock::now();
    for (int i = 0; i < (mp ? kSprint + 1 : kCount); ++i)
    {
      Action &a = g_actions[i];
      if (mp && !active) a.blocked = KeysHeld(i);
      uint32_t name = a.name.load();
      if (online && UsesKeyOnline(i) && !online_gameplay)
      {
        if (keys)
        {
          Held(i); // Block a key held in a menu until it is released.
        }
        continue;
      }
      bool held = keys && (!online || UsesKeyOnline(i)) && !a.weapon && name != UINT32_MAX && Held(i);
      if (held && a.down)
      {
        if (now >= a.next_repeat)
        {
          a.next_repeat = now + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(repeat));
          InputKey(ctx, base, viewport, a.user, name, kRepeat);
        }
        continue;
      }
      if (held == a.down)
      {
        continue;
      }
      a.down = held;
      if (held)
      {
        a.user = user;
        a.next_repeat = now + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(initial));
      }
      InputKey(ctx, base, viewport, a.user, name, held ? kPressed : kReleased);
    }
  }
} // namespace

namespace ao2::actionkeys
{
  void MoveVersusMenu(PPCContext &ctx, uint8_t *base, uint32_t viewport, int steps)
  {
    LookupVersusKeys(base);
    auto name = mpDirections[steps > 0];
    if (!name) return;
    for (int i = 0; i < std::abs(steps); ++i)
    {
      InputKey(ctx, base, viewport, 0, name, kPressed);
      InputKey(ctx, base, viewport, 0, name, kReleased);
    }
  }

  void MountInputConfig(rex::Runtime *runtime)
  {
    auto *vfs = runtime ? runtime->file_system() : nullptr;
    if (!vfs)
    {
      return;
    }
    const bool mp = ao2::mp::IsVersus();
    const char *cooked = mp ? "\\AO3MPGame\\Config\\Xenon\\Cooked" : kCookedDir;
    fs::path source = runtime->game_data_root() / (mp ? "AO3MPGame" : "AO3Game") / "Config" / "Xenon" / "Cooked" / "coalesced.ini";
    std::string data;
    if (!ReadFile(source, data))
    {
      REXLOG_WARN("action_keys: cannot read {}", rex::path_to_utf8(source));
      return;
    }
    std::string patched = PatchCoalesced(data);
    if (patched.empty())
    {
      return;
    }
    fs::path dir = runtime->cache_root() / (mp ? "mp_input_config" : "input_config");
    fs::path target = dir / "coalesced.ini";
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string existing;
    if (!ReadFile(target, existing) || existing != patched)
    {
      std::ofstream file(target, std::ios::binary | std::ios::trunc);
      file.write(patched.data(), std::streamsize(patched.size()));
      if (!file)
      {
        REXLOG_WARN("action_keys: cannot write {}", rex::path_to_utf8(target));
        return;
      }
    }
    // Over the folder of the game's own file (the VFS takes the longest
    // matching mount path).
    std::string game;
    if (!vfs->FindSymbolicLink("game:", game) || game.empty())
    {
      game = "\\Device\\Harddisk0\\Partition1";
    }
    while (!game.empty() && (game.back() == '\\' || game.back() == '/'))
    {
      game.pop_back();
    }
    auto device = std::make_unique<rex::filesystem::HostPathDevice>(game + cooked, dir, true);
    if (!device->Initialize() || !vfs->RegisterDevice(std::move(device)))
    {
      REXLOG_WARN("action_keys: cannot mount {}", rex::path_to_utf8(dir));
      return;
    }
    g_mounted = true;
    REXLOG_INFO("action_keys: input configuration with separate keys at {}{}", game, cooked);
  }

  void Attach(rex::ui::Window *window)
  {
    if (window)
    {
      g_hwnd = static_cast<HWND>(window->GetNativeWindowHandle());
    }
  }

  uint16_t PadExtra(const uint8_t *base, uint16_t buttons)
  {
    bool focused = Focused();
    static bool wheel_from_game = false;
    bool y = (buttons & kPadY) != 0;
    if (!y || !focused || ao2::menumouse::MenuUp())
      wheel_from_game = false;
    else if (!g_y_held)
      wheel_from_game = ao2::mouse::PlayerInControl();
    g_y_held = y;
    uint16_t extra = WeaponWheel(base, focused);
    constexpr uint16_t kWheelKeys = 0x030F; // D-pad and the shoulders (scope / silencer)
    extra |= ao2::mouse::WheelDirection(wheel_from_game, ((extra | buttons) & kWheelKeys) != 0);
    if (!focused)
    {
      return extra;
    }
    return extra | CombinedActionButtons();
  }

  uint16_t CombinedActionButtons()
  {
    uint16_t extra = 0;
    if (Focused() && !SplitEnabled())
    {
      for (int i : {kUse, kRoll, kSprint})
      {
        if (Held(i))
        {
          extra |= g_actions[i].pad;
        }
      }
    }
    return extra;
  }

  bool SeparateCrouchHeld()
  {
    return SplitEnabled() && g_actions[kCrouch].name.load() != UINT32_MAX && Focused() && KeysHeld(kCrouch) && !ao2::shooterkeys::MenuLayer();
  }

  bool UseKeyHeld()
  {
    return Focused() && KeysHeld(kUse) && !ao2::shooterkeys::MenuLayer();
  }

  bool FeignDeathAvailable()
  {
    return REXCVAR_GET(ao2_split_a) && g_mounted.load() && g_actions[kFeignDeath].name.load() != UINT32_MAX;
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
        // Normal weapon requests only use press/release. Older builds
        // discard repeats on these reserved keys without switching weapons.
        if (weapon == 0 && event == kRepeat)
          g_story_votes.Replay(LoadU32(base, record + 616), LoadU32(base, record + 52), amount);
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
} // namespace ao2::actionkeys

bool ao2::coop::StoryDlcAgreed(const uint8_t *base)
{
  return SessionPlayers(base) == 2 && g_story_votes.Agreed(SyncFrame(base));
}

namespace
{
  // TU3 82C5C310 submits the local record(s) before 82C97D60 processes
  // incoming ones. 82C65490 writes keys relative to recorder +4, and
  // 82C690EC transmits each key, event and amount as one byte apiece.
  void RecordStoryVote(uint8_t *base, uint32_t sync, uint32_t frame)
  {
    using namespace ao2::guest;
    using Votes = ao2::checkpoints::StoryVotes;
    static uint32_t last_frame = UINT32_MAX;
    static bool enabled = false, available = false;
    if (ao2::coop::SessionPlayers(base) != 2 || frame <= last_frame)
    {
      g_story_votes = {};
      enabled = available = false;
      last_frame = UINT32_MAX;
      if (ao2::coop::SessionPlayers(base) != 2)
        return;
    }
    const bool first = last_frame == UINT32_MAX;
    last_frame = frame;
    if (!WeaponKeysKnown())
      return;

    const bool option = rex::cvar::Query<bool>("ao2_story_dlc");
    const bool changed = option != enabled;
    if (!first && !changed && frame % Votes::kInterval != 0)
      return;
    if (first || changed || frame % 256 == 0)
    {
      enabled = option;
      available = ao2::coop::LocalStoryDlc();
    }

    // One local player per online machine. Never issue two votes for
    // one installation, or displace a real input when the record is full.
    uint32_t recorder = 0;
    for (uint32_t slot = 4; slot <= 16; slot += 4)
      if (auto local = LoadU32(base, sync + slot))
      {
        if (recorder)
          return;
        recorder = local;
      }
    if (!recorder)
      return;
    const auto record = recorder + 4;
    const auto count = LoadU32(base, record + ao2::actionkeys::kRecordKeyCount);
    if (count >= ao2::actionkeys::kRecordKeyMax)
      return;
    const auto key = record + ao2::actionkeys::kRecordKeys + count * 12;
    StoreU32(base, key, g_weapon_key_index[0].load());
    StoreU32(base, key + 4, kRepeat);
    StoreU32(base, key + 8, available ? Votes::kYes : Votes::kNo);
    StoreU32(base, record + ao2::actionkeys::kRecordKeyCount, count + 1);
  }
}

extern "C" REX_FUNC(__imp__sub_82C5C310);
extern "C" REX_FUNC(sub_82C5C310)
{
  RecordStoryVote(base, ctx.r3.u32, ctx.r4.u32);
  __imp__sub_82C5C310(ctx, base);
}

// The viewport's pad poll: every pad's buttons become key events
// (r3 = the viewport, f1 = the frame's time).
extern "C" REX_FUNC(__imp__mp_sub_82F90E88);
extern "C" REX_FUNC(mp_sub_82F90E88)
{
  auto viewport = ctx.r3.u32;
  __imp__mp_sub_82F90E88(ctx, base);
  if (viewport && g_hwnd) Poll(ctx, base, viewport, true);
}

extern "C" REX_FUNC(__imp__sub_82CFCD78);
extern "C" REX_FUNC(sub_82CFCD78)
{
  uint32_t viewport = ctx.r3.u32;
  // A loading movie polls on its own thread: not while the game thread closes the GFx movies.
  auto lock = ao2::gfx::InputLock();
  __imp__sub_82CFCD78(ctx, base);
  if (viewport)
  {
    Poll(ctx, base, viewport);
    // Online co-op: the mouse's turn into the lockstep record (mouse_aim.cpp).
    ao2::mouse::AfterPadPoll(ctx, base, viewport);
  }
}

// MP TU3 has its own intention table (+220) and FName indices.
extern "C" REX_FUNC(__imp__mp_sub_82F080B0);
extern "C" REX_FUNC(mp_sub_82F080B0)
{
  const auto dash = mpDash.load();
  if (ctx.r5.u8 != 0 || dash == UINT32_MAX || ctx.r4.u64 != (uint64_t(dash) << 32))
    return __imp__mp_sub_82F080B0(ctx, base);

  PPCContext held = ctx;
  __imp__mp_sub_82F080B0(ctx, base);
  if (ctx.r3.u32)
  {
    // An idle pad binding must not release a held keyboard Dash.
    held.r5.u64 = 4;
    __imp__mp_sub_82F080B0(held, base);
    ctx.r3.u64 = held.r3.u32 == 0;
  }
}

// TCPlayerInput::GetDigitalIntention.
extern "C" REX_FUNC(__imp__sub_82DAB788);
extern "C" REX_FUNC(sub_82DAB788)
{
  constexpr uint64_t kDash = uint64_t{848} << 32; // FName index and number.
  constexpr uint64_t kContextSensitiveItem1 = uint64_t{834} << 32;
  constexpr uint32_t kDoorUseReleased = 0x825E02D4;
  constexpr uint8_t kNotHeld = 0, kHeld = 4;
  if (ctx.r5.u8 == kNotHeld &&
      (ctx.r4.u64 == kDash || (ctx.lr == kDoorUseReleased && ctx.r4.u64 == kContextSensitiveItem1)))
  {
    // The stock query returns true if any binding is up. A resting pad A
    // cancelled Shift sprint and made the door treat held Interact as a tap.
    // Preserve the stock result when the intention has no active inputs.
    PPCContext held = ctx;
    __imp__sub_82DAB788(ctx, base);
    if (ctx.r3.u32)
    {
      held.r5.u64 = kHeld;
      __imp__sub_82DAB788(held, base);
      ctx.r3.u64 = held.r3.u32 == 0;
    }
    return;
  }

  // The controller tries SlideIntoCover before Roll and Dodge. All three
  // normally trigger on release because A also sprints. Present the dedicated
  // key's press as a release to those checks and mask its actual release.
  constexpr uint32_t kCheckCover = 0x82489E64, kCheckRoll = 0x8248A2AC, kCheckDodge = 0x8248A2DC;
  if (ctx.lr == kCheckCover || ctx.lr == kCheckRoll || ctx.lr == kCheckDodge)
  {
    using ao2::guest::LoadU32;
    using ao2::guest::StoreU32;
    uint32_t input = ctx.r3.u32;
    uint32_t entry = ControlInputForKey(base, input, g_actions[kRoll].name.load());
    if (entry)
    {
      uint32_t change = LoadU32(base, entry + 24);
      if (change + 1 == LoadU32(base, input + 180) && !(change & 0x80000000))
      {
        uint32_t amount = LoadU32(base, entry + 20);
        StoreU32(base, entry + 20, 0);
        if (!amount)
          StoreU32(base, entry + 24, change | 0x80000000);
        __imp__sub_82DAB788(ctx, base);
        StoreU32(base, entry + 20, amount);
        StoreU32(base, entry + 24, change);
        return;
      }
    }
  }
  __imp__sub_82DAB788(ctx, base);
}
