// input_script.cpp - Scripted gamepad input for automated testing.
//
// The game polls the pad through the XDK's XInputGetState (sub_82E93980,
// r3 = user, r4 = XINPUT_STATE*: the one caller of XamInputGetState). Buttons
// from a script are merged into its result, so tests can drive the menus
// without the window having focus.
//
// Script: space-separated steps, from --ao2_input_script=... at startup or
// from the file input.script in the working directory (read and deleted when
// it appears). Steps: a b x y start back up down left right lb rb ls rs lt rt
// (tap for 150 ms, then 150 ms released), the same names with + or - to hold
// or release until further notice (lt+ ... lt-), waitNNN (milliseconds),
// lxN / lyN / rxN / ryN (stick axis held at N, -32768..32767, until set
// again; lx0 releases), skip (the cutscene skip key), invite (invites every
// player found, as the players window's Invite button) and accept (accepts
// the invite on the screen, as its key), debug / players (open or close the
// F1 debug menu / the players window, as their keys), rooms (the players
// window on its Open rooms page), join (JOIN to the first open room, as its
// button), teleport (the debug
// menu's co-op teleport, coop_teleport.cpp), mxN / myN (the mouse moved by N
// counts, mouse_aim.cpp). The mouse also becomes the right stick here where
// it does not aim natively (ao2::mouse::TakeStickFallback).
#include <algorithm>
#include <atomic>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "action_keys.h"
#include "steam_net.h"
#include <cstring>
#include "autopilot.h"
#include "coop.h"
#include "coop_invite.h"
#include "cutscene_skip.h"
#include "debug_menu.h"
#include "input_script.h"
#include "split_join.h"
#include "menu_mouse.h"
#include "menu_settings.h"
#include "mouse_aim.h"
#include "shooter_keys.h"
#include "ue3_reflect.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

REXCVAR_DEFINE_STRING(ao2_input_script, "", "Debug",
                      "Scripted pad input (also from input.script): a b x y start back up down left right lb rb ls "
                      "rs lt rt [+|-] waitNNN lxN lyN rxN ryN");

namespace
{
  using clock = std::chrono::steady_clock;

  // Inputs: XINPUT buttons in the low 16 bits, then the triggers.
  constexpr uint32_t kLeftTrigger = 1u << 16;
  constexpr uint32_t kRightTrigger = 1u << 17;

  struct Step
  {
    enum Kind : uint8_t
    {
      kHold,    // inputs held for ms (0 inputs = wait)
      kLatch,   // inputs held from now on
      kRelease, // latched inputs released
      kMouse,   // mouse moved by dx, dy
      kSkip,    // the cutscene skip key
      kInvite,  // inputs = 0: invite every player found, 1: accept the invite, 2: the debug menu, 3: the players window,
                // 4: the co-op teleport
      kStick,   // stick axis (inputs = 0..3: lx ly rx ry) held at ms (as int16)
    } kind;
    uint32_t inputs;
    uint32_t ms;
    float dx = 0.0f;
    float dy = 0.0f;
  };

  std::mutex g_mutex;
  std::deque<Step> g_steps;
  bool g_loaded_cvar = false;
  clock::time_point g_step_end;
  bool g_step_active = false;
  uint32_t g_latched = 0;
  int16_t g_sticks[4] = {}; // lx ly rx ry
  uint32_t g_last_inputs = 0;
  uint32_t g_packet = 0x10000;
  clock::time_point g_next_file_check;

  uint32_t InputMask(const std::string &name)
  {
    static const struct
    {
      const char *name;
      uint32_t mask;
    } kInputs[] = {{"up", 0x0001},   {"down", 0x0002}, {"left", 0x0004},      {"right", 0x0008},
                   {"start", 0x0010}, {"back", 0x0020}, {"ls", 0x0040},        {"rs", 0x0080},
                   {"lb", 0x0100},   {"rb", 0x0200},   {"a", 0x1000},         {"b", 0x2000},
                   {"x", 0x4000},    {"y", 0x8000},    {"lt", kLeftTrigger}, {"rt", kRightTrigger}};
    for (const auto &b : kInputs)
    {
      if (name == b.name)
      {
        return b.mask;
      }
    }
    return 0;
  }

  void Parse(const std::string &script)
  {
    std::istringstream in(script);
    std::string token;
    while (in >> token)
    try
    {
      if (token.rfind("wait", 0) == 0)
      {
        g_steps.push_back({Step::kHold, 0, uint32_t(std::stoul(token.substr(4)))});
      }
      else if (token.size() > 2 && (token.rfind("mx", 0) == 0 || token.rfind("my", 0) == 0))
      {
        float n = std::stof(token.substr(2));
        g_steps.push_back({Step::kMouse, 0, 0, token[1] == 'x' ? n : 0.0f, token[1] == 'y' ? n : 0.0f});
      }
      else if (token.size() > 2 && (token[0] == 'l' || token[0] == 'r') && (token[1] == 'x' || token[1] == 'y') &&
               (token[2] == '-' || (token[2] >= '0' && token[2] <= '9')))
      {
        uint32_t axis = (token[0] == 'r' ? 2u : 0u) + (token[1] == 'y' ? 1u : 0u);
        int v = std::clamp(std::stoi(token.substr(2)), -32768, 32767);
        g_steps.push_back({Step::kStick, axis, uint32_t(int32_t(v))});
      }
      else if (token == "skip")
      {
        g_steps.push_back({Step::kSkip, 0, 0});
      }
      else if (token == "invite" || token == "accept" || token == "debug" || token == "players" ||
               token == "teleport" || token == "rooms" || token == "join")
      {
        uint32_t what = token == "accept"     ? 1u
                        : token == "debug"    ? 2u
                        : token == "players"  ? 3u
                        : token == "teleport" ? 4u
                        : token == "rooms"    ? 5u
                        : token == "join"     ? 6u
                                              : 0u;
        g_steps.push_back({Step::kInvite, what, 0});
      }
      else if (char last = token.back(); (last == '+' || last == '-') && InputMask(token.substr(0, token.size() - 1)))
      {
        g_steps.push_back({last == '+' ? Step::kLatch : Step::kRelease, InputMask(token.substr(0, token.size() - 1)), 0});
      }
      else if (uint32_t mask = InputMask(token))
      {
        g_steps.push_back({Step::kHold, mask, 150});
        g_steps.push_back({Step::kHold, 0, 150});
      }
    }
    catch (const std::exception &)
    {
      // A malformed number ("ly-", "wait"): skip the step.
    }
  }

  void PollSources(clock::time_point now)
  {
    if (!g_loaded_cvar)
    {
      g_loaded_cvar = true;
      Parse(REXCVAR_GET(ao2_input_script));
    }
    if (now < g_next_file_check)
    {
      return;
    }
    g_next_file_check = now + std::chrono::milliseconds(500);
    std::error_code ec;
    if (!std::filesystem::exists("input.script", ec))
    {
      return;
    }
    std::ifstream f("input.script");
    std::stringstream text;
    text << f.rdbuf();
    f.close();
    std::filesystem::remove("input.script", ec);
    Parse(text.str());
  }

  // Inputs the script holds right now; false when no script is running.
  bool CurrentInputs(uint32_t &inputs)
  {
    std::lock_guard lock(g_mutex);
    auto now = clock::now();
    PollSources(now);
    uint32_t held = 0;
    while (!g_steps.empty())
    {
      Step &step = g_steps.front();
      if (step.kind != Step::kHold)
      {
        if (step.kind == Step::kLatch)
        {
          g_latched |= step.inputs;
        }
        else if (step.kind == Step::kRelease)
        {
          g_latched &= ~step.inputs;
        }
        else if (step.kind == Step::kStick)
        {
          g_sticks[step.inputs & 3] = int16_t(int32_t(step.ms));
          ++g_packet;
        }
        else if (step.kind == Step::kMouse)
        {
          ao2::mouse::InjectDelta(step.dx, step.dy);
        }
        else if (step.kind == Step::kSkip)
        {
          ao2::skip::Request();
        }
        else if (step.kind == Step::kInvite)
        {
          if (step.inputs == 1)
          {
            ao2::invite::AcceptPendingInvite();
          }
          else if (step.inputs == 2)
          {
            ao2::debug::Toggle();
          }
          else if (step.inputs == 3)
          {
            ao2::invite::TogglePlayers();
          }
          else if (step.inputs == 4)
          {
            ao2::coop::RequestTeleport();
          }
          else if (step.inputs == 5)
          {
            ao2::invite::ShowRooms();
          }
          else if (step.inputs == 6)
          {
            ao2::invite::JoinFirstRoom();
          }
          else
          {
            ao2::invite::InviteAll();
          }
        }
        g_steps.pop_front();
        continue;
      }
      if (!g_step_active)
      {
        g_step_active = true;
        g_step_end = now + std::chrono::milliseconds(step.ms);
      }
      if (now < g_step_end)
      {
        held = step.inputs;
        break;
      }
      g_steps.pop_front();
      g_step_active = false;
    }
    bool sticks = g_sticks[0] || g_sticks[1] || g_sticks[2] || g_sticks[3];
    if (g_steps.empty() && !g_latched && !sticks)
    {
      g_last_inputs = 0;
      return false;
    }
    inputs = held | g_latched;
    if (inputs != g_last_inputs)
    {
      g_last_inputs = inputs;
      ++g_packet;
    }
    return true;
  }

  void Store16(uint8_t *p, uint16_t v)
  {
    p[0] = uint8_t(v >> 8);
    p[1] = uint8_t(v);
  }
  void Store32(uint8_t *p, uint32_t v)
  {
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
  }
  void AddThumb(uint8_t *p, int32_t delta)
  {
    int32_t v = int16_t((p[0] << 8) | p[1]) + delta;
    Store16(p, uint16_t(int16_t(std::clamp(v, -32768, 32767))));
  }
} // namespace

namespace ao2::input
{
  void Run(const std::string &script)
  {
    std::lock_guard lock(g_mutex);
    Parse(script);
  }
} // namespace ao2::input

// sub_82C7E360 (online play: which pad the signed-in player is on) reads the
// pad only to see that it is connected. Given the mouse it would take the
// movement before the game's own poll does.
constexpr uint32_t kAfterOnlinePadCheck = 0x82C7E454;

// DWORD XInputGetState(DWORD user, XINPUT_STATE *state)
extern "C" REX_FUNC(__imp__sub_82E93980);
static void PadPoll(PPCContext &ctx, uint8_t *base, uint32_t user, uint32_t state, uint32_t caller);

extern "C" REX_FUNC(sub_82E93980)
{
  uint32_t user = ctx.r3.u32;
  uint32_t state = ctx.r4.u32;
  uint32_t caller = uint32_t(ctx.lr);
  __imp__sub_82E93980(ctx, base);
  if (ao2::steam::OverlayBlocksInput())
  {
    if (user == 0) ao2::invite::NoteGuideInput(true, 0);
    if (state && ctx.r3.u32 == 0)
      std::memset(base + state + 4, 0, 12);
    return;
  }
  // One poll's object checks (the menus' movies, their names, the keyboard
  // controller's IsA) share the readable regions VirtualQuery found: asked
  // per check they took over half the game thread (80 FPS at 02_051). Only
  // for this call: the cache that outlived it crashed (crash_20261114_000231).
  ao2::ue3::ScanScope readable_cache;
  PadPoll(ctx, base, user, state, caller);
  // The port's pages in the options menu take their presses from the pad as
  // it ends up (menu_settings.cpp).
  if (state && (user & 0xFF) == ao2::mouse::KeyboardUser() && ctx.r3.u32 == 0 && caller != kAfterOnlinePadCheck)
  {
    ao2::menusettings::FilterPad(ctx, base, state);
  }
  if (user == 0 && state && ctx.r3.u32 == 0 && ao2::steam::Running())
    ao2::invite::NoteGuideInput(false, uint16_t(base[state + 4]) << 8);
}

static void PadPoll(PPCContext &ctx, uint8_t *base, uint32_t user, uint32_t state, uint32_t caller)
{
  if (!state)
  {
    return;
  }
  user &= 0xFF;
  // Filter before PlayerOnePoll can start F13 and before the gamepad-only
  // second player returns without going through the keyboard menu handler.
  if (ctx.r3.u32 == 0 && ao2::split::ConsumeJoinA(user, (base[state + 4] & 0x10) != 0))
    base[state + 4] &= ~0x10;
  // Split-screen: who pressed last (a pause menu or the shop shows their
  // button pictures, keyboard_prompts.cpp).
  if (user < 2 && ao2::split::Diagnose())
  {
    static std::atomic<uint16_t> seen[2];
    uint16_t buttons = uint16_t((base[state + 4] << 8) | base[state + 5]);
    uint16_t fresh = buttons & ~seen[user].exchange(buttons, std::memory_order_relaxed);
    if (fresh)
    {
      REXLOG_INFO("split_join: poll of user {} (connected {}): new buttons {:04X}, keyboard user {}", user,
                  ctx.r3.u32 == 0, fresh, ao2::mouse::KeyboardUser());
    }
  }
  if (user < 2 && ctx.r3.u32 == 0 && ao2::split::Playing())
  {
    // The keyboard player's keys and mouse buttons from the runtime (a key
    // bound to an action, such as the shop's, is no pad button); the other
    // player's pad buttons from their state.
    static std::atomic<uint16_t> prev[2];
    uint16_t buttons = uint16_t((base[state + 4] << 8) | base[state + 5]);
    bool pressed = (buttons & ~prev[user].exchange(buttons, std::memory_order_relaxed)) != 0;
    if (user == ao2::mouse::KeyboardUser())
    {
      using Fn = uint32_t (*)();
      static Fn presses = []() -> Fn {
        HMODULE runtime = GetModuleHandleW(L"rexruntime.dll");
        return runtime ? reinterpret_cast<Fn>(GetProcAddress(runtime, "rex_input_key_presses")) : nullptr;
      }();
      static std::atomic<uint32_t> seen{0};
      uint32_t now = presses ? presses() : 0;
      pressed = presses ? seen.exchange(now, std::memory_order_relaxed) != now : pressed;
    }
    if (pressed)
    {
      ao2::split::NotePress(user);
    }
  }
  // Player 1's poll: their press on Campaign Mode's split-screen item, and the
  // split-screen started once both players have their devices (menu_mouse.cpp).
  if (user == 0)
  {
    ao2::menumouse::PlayerOnePoll(ctx, base, state);
  }
  // Scripted input drives player 1; the mouse (the right stick where it does
  // not aim) goes to the player with the keyboard.
  bool keyboard = user == ao2::mouse::KeyboardUser();
  if (user != 0 && !keyboard)
  {
    return;
  }
  if (keyboard)
  {
    // The menus take the mouse and Esc (menu_mouse.cpp).
    ao2::menumouse::OnPadPoll(ctx, base, state);
    if (ctx.r3.u32 == 0 && ao2::actionkeys::SeparateCrouchHeld())
      base[state + 5] &= ~0x40; // keyboard crouch now has its own recorded input
    // Walking, the diagonals, the wheel, aim toggle (shooter_keys.cpp).
    if (ctx.r3.u32 == 0 && caller != kAfterOnlinePadCheck)
    {
      ao2::shooterkeys::Apply(base + state);
    }
  }
  uint32_t inputs = 0;
  bool scripted = user == 0 && CurrentInputs(inputs);
  int32_t rx = 0, ry = 0;
  bool mouse = keyboard && ctx.r3.u32 == 0 && caller != kAfterOnlinePadCheck && ao2::mouse::TakeStickFallback(rx, ry);
  // The action / roll / sprint / weapon keys where they are pad buttons
  // (action_keys.cpp).
  uint16_t fallback =
      keyboard && ctx.r3.u32 == 0 ? ao2::actionkeys::PadExtra(base, uint16_t((base[state + 4] << 8) | base[state + 5]))
                                  : 0;
  inputs |= fallback;
  if (keyboard && ctx.r3.u32 == 0)
  {
    // The player's own buttons (pad and keys), for a route recording.
    ao2::autopilot::NotePlayerButtons(uint16_t((base[state + 4] << 8) | base[state + 5]) | fallback |
                                          (ao2::actionkeys::UseKeyHeld() ? 0x1000 : 0),
                                      base[state + 6], base[state + 7]);
  }
  // The autopilot (autopilot.cpp) drives player 1 too.
  ao2::autopilot::Pad pilot{};
  bool autopilot = user == 0 && ao2::autopilot::CurrentPad(pilot);
  if (autopilot)
  {
    inputs |= pilot.buttons;
  }
  if (!scripted && !mouse && !fallback && !autopilot)
  {
    return;
  }
  // XINPUT_STATE: dwPacketNumber, wButtons, triggers, thumbsticks (big-endian).
  uint8_t *p = base + state;
  if (ctx.r3.u32 != 0)
  {
    // No real pad: report a connected, idle one.
    std::memset(p, 0, 16);
  }
  uint16_t real = uint16_t((p[4] << 8) | p[5]);
  Store32(p, g_packet + pilot.packet + (ctx.r3.u32 == 0 ? (p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]) : 0));
  Store16(p + 4, uint16_t(real | inputs));
  if (inputs & kLeftTrigger)
  {
    p[6] = 0xFF;
  }
  if (inputs & kRightTrigger)
  {
    p[7] = 0xFF;
  }
  if (autopilot)
  {
    p[6] = std::max(p[6], pilot.lt);
    p[7] = std::max(p[7], pilot.rt);
    AddThumb(p + 8, pilot.lx);
    AddThumb(p + 10, pilot.ly);
    AddThumb(p + 12, pilot.rx);
    AddThumb(p + 14, pilot.ry);
  }
  if (scripted)
  {
    std::lock_guard lock(g_mutex);
    for (uint32_t i = 0; i < 4; ++i)
    {
      AddThumb(p + 8 + i * 2, g_sticks[i]);
    }
  }
  if (mouse)
  {
    AddThumb(p + 12, rx);
    AddThumb(p + 14, ry);
  }
  ctx.r3.u64 = 0;
}
