// shooter_keys.cpp - What a PC shooter's keyboard and mouse do that a pad's
// buttons do not.
//
// The SDK's keyboard device is a pad: WASD push the left stick to its edges
// and the mouse buttons are buttons. On top of that, in the XInputGetState
// hook (input_script.cpp), for the keyboard's user:
//  - movement (on foot): WASD held together pushed the stick to its corner (x and y at
//    full each, 141% of a full push); the keys' direction goes onto the
//    stick's circle, as a pad's stick is. The walk key (ao2_key_walk, held or
//    toggled) pushes it part way (ao2_walk_speed): the game walks with the
//    stick half pushed. While the keys are held they are the stick (a pad's
//    stick at the same time is not added).
//  - the mouse wheel: each notch taps a pad button (ao2_wheel_up / _down: Y,
//    the next gun, in the game; ao2_wheel_menu_*: the D-pad in menus, pauses
//    and cutscenes). A tap is held 70 ms and let go for 50 ms before the next
//    one: the game polls the pad once a simulation step.
//  - aiming as a toggle (ao2_aim_toggle): a press of the left trigger's key
//    (RMB) holds LT until the next press; let go outside the game.
//  - the menus' keys (ao2_menu_keys): while a menu screen is up
//    (menu_mouse.cpp) the keys of a PC game's menus press the pad's buttons -
//    Enter / Space confirm (A), Esc / Backspace go back (B), Q / E are the
//    bumpers (the screens' tabs), Z / X the triggers, R / F are X / Y
//    (ao2_menu_key_*). A key of that layer no longer presses its game bind
//    there (Q is not Y), and the action keys (E, Space, Shift) send nothing
//    (action_keys.cpp). A key held when a menu comes up keeps its game bind
//    until it is let go: the Esc or Q that opened the screen does not also
//    press inside it. The button pictures show the layer's keys meanwhile
//    (keyboard_prompts.cpp). Esc itself is menu_mouse.cpp's.
// All of that is pad input, so online co-op's lockstep carries it as it is.
#include "shooter_keys.h"
#include "mp_mode.h"

#include "menu_mouse.h"
#include "mouse_aim.h"
#include "perf_host.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>

REXCVAR_DEFINE_STRING(ao2_key_walk, "CapsLock", "Input",
                      "Keyboard: walk (the movement keys push the stick part way); comma-separated keys, none = "
                      "nothing");
REXCVAR_DEFINE_BOOL(ao2_walk_toggle, true, "Input", "The walk key turns walking on and off instead of while held");
REXCVAR_DEFINE_DOUBLE(ao2_walk_speed, 0.45, "Input", "How far the walk key pushes the stick (1 = all the way)")
    .range(0.1, 1.0);
REXCVAR_DEFINE_BOOL(ao2_keyboard_circle, true, "Input",
                    "Movement keys held together push the stick onto its circle (diagonals no faster than straight)");
REXCVAR_DEFINE_STRING(ao2_wheel_up, "Y", "Input",
                      "Mouse wheel up in the game: the pad button a notch taps (A B X Y LB RB LT RT L3 R3 Up Down "
                      "Left Right Back Start; none = nothing)");
REXCVAR_DEFINE_STRING(ao2_wheel_down, "Y", "Input", "Mouse wheel down in the game: the pad button a notch taps");
REXCVAR_DEFINE_STRING(ao2_wheel_menu_up, "Up", "Input",
                      "Mouse wheel up in menus, pauses and cutscenes: the pad button a notch taps");
REXCVAR_DEFINE_STRING(ao2_wheel_menu_down, "Down", "Input",
                      "Mouse wheel down in menus, pauses and cutscenes: the pad button a notch taps");
REXCVAR_DEFINE_BOOL(ao2_aim_toggle, false, "Input",
                    "Keyboard: the aim key (the left trigger's, RMB) aims until pressed again instead of while held");
REXCVAR_DEFINE_BOOL(ao2_menu_keys, true, "Input",
                    "Menus: the ao2_menu_key_* keys press the pad's buttons instead of the game's binds");
REXCVAR_DEFINE_STRING(ao2_menu_key_a, "Return,Space", "Input", "Menus: confirm (A); comma-separated keys");
REXCVAR_DEFINE_STRING(ao2_menu_key_b, "Escape,Backspace", "Input", "Menus: back (B)");
REXCVAR_DEFINE_STRING(ao2_menu_key_x, "R", "Input", "Menus: X");
REXCVAR_DEFINE_STRING(ao2_menu_key_y, "F", "Input", "Menus: Y");
REXCVAR_DEFINE_STRING(ao2_menu_key_lb, "Q", "Input", "Menus: LB (the previous tab)");
REXCVAR_DEFINE_STRING(ao2_menu_key_rb, "E", "Input", "Menus: RB (the next tab)");
REXCVAR_DEFINE_STRING(ao2_menu_key_lt, "Z,PageUp", "Input", "Menus: LT");
REXCVAR_DEFINE_STRING(ao2_menu_key_rt, "X,PageDown", "Input", "Menus: RT");

namespace
{
  using clock = std::chrono::steady_clock;

  // Pad buttons in the low 16 bits, then the triggers.
  constexpr uint32_t kLeftTrigger = 1u << 16;
  constexpr uint32_t kRightTrigger = 1u << 17;
  constexpr auto kTapHeld = std::chrono::milliseconds(70);
  constexpr auto kTapGap = std::chrono::milliseconds(50);
  constexpr size_t kMaxQueued = 3;

  HWND g_hwnd = nullptr;
  std::mutex g_mutex;
  int32_t g_scroll = 0;           // wheel movement not yet a notch (UI thread, under g_mutex)
  std::deque<bool> g_notches;     // true = up (under g_mutex)
  // The tap being played (game thread): its button and when it started.
  uint32_t g_tap = 0;
  clock::time_point g_tap_start;
  bool g_tap_active = false;
  bool g_walk_down = false, g_walking = false;
  bool g_aim_down = false, g_aiming = false;

  class WheelListener : public rex::ui::WindowInputListener
  {
  public:
    void OnMouseWheel(rex::ui::MouseEvent &e) override
    {
      if (!g_hwnd || GetForegroundWindow() != g_hwnd || e.scroll_y() == 0 ||
          (ao2::mp::IsVersus() && (mp_ui::MenuVisible() || ao2::menu::IsOpen())))
      {
        return;
      }
      constexpr int32_t kDetent = int32_t(rex::ui::MouseEvent::kScrollPerDetent);
      std::lock_guard lock(g_mutex);
      // A turn the other way drops what was left of the last one.
      if ((g_scroll > 0) != (e.scroll_y() > 0))
      {
        g_scroll = 0;
      }
      g_scroll += e.scroll_y();
      while (std::abs(g_scroll) >= kDetent)
      {
        bool up = g_scroll > 0;
        g_scroll -= up ? kDetent : -kDetent;
        if (g_notches.size() < kMaxQueued)
        {
          g_notches.push_back(up);
        }
      }
    }
  };
  WheelListener g_listener;

  std::string Trim(std::string s)
  {
    s.erase(0, s.find_first_not_of(" \t"));
    s.erase(s.find_last_not_of(" \t") + 1);
    return s;
  }

  std::vector<std::string> Split(const std::string &s)
  {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size())
    {
      size_t end = std::min(s.find(',', start), s.size());
      std::string t = Trim(s.substr(start, end - start));
      if (!t.empty())
      {
        out.push_back(t);
      }
      start = end + 1;
    }
    return out;
  }

  // A key list ("CapsLock", "Shift+W, Up") as combinations of virtual keys,
  // kept until the setting changes.
  struct Keys
  {
    std::string text;
    std::vector<std::vector<int>> combos;

    const std::vector<std::vector<int>> &Combos(const std::string &setting)
    {
      if (setting != text)
      {
        text = setting;
        combos.clear();
        for (const std::string &token : Split(setting))
        {
          std::vector<int> combo;
          size_t start = 0;
          while (start <= token.size())
          {
            size_t end = std::min(token.find('+', start), token.size());
            std::string part = Trim(token.substr(start, end - start));
            int vk = part.empty() ? 0 : int(rex::ui::ParseVirtualKey(part));
            if (vk <= 0 || vk > 0xFF)
            {
              combo.clear();
              break;
            }
            combo.push_back(vk);
            start = end + 1;
          }
          if (!combo.empty())
          {
            combos.push_back(std::move(combo));
          }
        }
      }
      return combos;
    }

    static bool ComboHeld(const std::vector<int> &combo)
    {
      return std::all_of(combo.begin(), combo.end(), [](int vk) { return ao2::menu::KeyHeld(vk); });
    }

    bool Held(const std::string &setting)
    {
      const auto &all = Combos(setting);
      return std::any_of(all.begin(), all.end(), ComboHeld);
    }
  };

  Keys g_walk_keys, g_aim_keys, g_move_keys[4]; // up, down, left, right

  // A pad button's name, 0 for none / unknown.
  uint32_t PadButton(const std::string &name)
  {
    static const struct
    {
      const char *name;
      uint32_t bits;
    } kButtons[] = {
        {"Up", 0x0001},     {"Down", 0x0002},  {"Left", 0x0004},       {"Right", 0x0008},
        {"Start", 0x0010},  {"Back", 0x0020},  {"L3", 0x0040},         {"R3", 0x0080},
        {"LB", 0x0100},     {"RB", 0x0200},    {"A", 0x1000},          {"B", 0x2000},
        {"X", 0x4000},      {"Y", 0x8000},     {"LT", kLeftTrigger},   {"RT", kRightTrigger},
    };
    std::string n = Trim(name);
    for (const auto &b : kButtons)
    {
      if (_stricmp(n.c_str(), b.name) == 0)
      {
        return b.bits;
      }
    }
    return 0;
  }

  int16_t Load16(const uint8_t *p)
  {
    return int16_t(uint16_t(p[0] << 8 | p[1]));
  }
  void Store16(uint8_t *p, int16_t v)
  {
    p[0] = uint8_t(uint16_t(v) >> 8);
    p[1] = uint8_t(v);
  }

  // The wheel's taps (game thread): the button pressed now, 0 for none.
  uint32_t WheelTap(bool in_game)
  {
    auto now = clock::now();
    if (g_tap_active && now - g_tap_start >= kTapHeld + kTapGap)
    {
      g_tap_active = false;
    }
    if (!g_tap_active)
    {
      bool up;
      {
        std::lock_guard lock(g_mutex);
        // Notches the menu takes itself go at once, no tap.
        while (!in_game && !g_notches.empty() && ao2::menumouse::TakeWheel(g_notches.front()))
        {
          g_notches.pop_front();
        }
        if (g_notches.empty())
        {
          return 0;
        }
        up = g_notches.front();
        g_notches.pop_front();
      }
      uint16_t screen = in_game ? 0 : ao2::menumouse::WheelButton(up);
      g_tap = screen ? screen
                     : PadButton(in_game ? (up ? REXCVAR_GET(ao2_wheel_up) : REXCVAR_GET(ao2_wheel_down))
                                         : (up ? REXCVAR_GET(ao2_wheel_menu_up) : REXCVAR_GET(ao2_wheel_menu_down)));
      g_tap_start = now;
      g_tap_active = true;
    }
    return now - g_tap_start < kTapHeld ? g_tap : 0;
  }

  // The movement keys onto the stick (p: XINPUT_STATE's thumbs).
  void Move(uint8_t *p, bool in_game)
  {
    static const char *const kBinds[4] = {"keybind_lstick_up", "keybind_lstick_down", "keybind_lstick_left",
                                          "keybind_lstick_right"};
    bool held[4];
    for (int i = 0; i < 4; ++i)
    {
      held[i] = g_move_keys[i].Held(rex::cvar::GetFlagByName(kBinds[i]));
    }
    double x = double(held[3]) - double(held[2]);
    double y = double(held[0]) - double(held[1]);

    bool walk_held = g_walk_keys.Held(REXCVAR_GET(ao2_key_walk));
    if (REXCVAR_GET(ao2_walk_toggle))
    {
      if (walk_held && !g_walk_down)
      {
        g_walking = !g_walking;
      }
    }
    else
    {
      g_walking = walk_held;
    }
    g_walk_down = walk_held;

    // On foot only: elsewhere (turrets, vehicles: throttle and steering on
    // one stick, menus) the SDK's push stays as it is.
    if ((x == 0.0 && y == 0.0) || !in_game)
    {
      return;
    }
    if (!g_walking && !REXCVAR_GET(ao2_keyboard_circle))
    {
      return;
    }
    double scale = 32767.0 / std::sqrt(x * x + y * y);
    if (!REXCVAR_GET(ao2_keyboard_circle))
    {
      scale = 32767.0;
    }
    if (g_walking)
    {
      scale *= REXCVAR_GET(ao2_walk_speed);
    }
    Store16(p + 8, int16_t(std::lround(x * scale)));
    Store16(p + 10, int16_t(std::lround(y * scale)));
  }

  // Aiming as a toggle (p: the XINPUT_STATE).
  void Aim(uint8_t *p, bool in_game)
  {
    bool held = g_aim_keys.Held(rex::cvar::GetFlagByName("keybind_left_trigger"));
    bool pressed = held && !g_aim_down;
    g_aim_down = held;
    if (!REXCVAR_GET(ao2_aim_toggle) || !in_game)
    {
      g_aiming = false;
      return;
    }
    if (pressed)
    {
      g_aiming = !g_aiming;
    }
    if (g_aiming)
    {
      p[6] = 0xFF;
    }
    else if (held)
    {
      p[6] = 0; // the press that let go: the key still down is not aiming
    }
  }
  // ------------------------------------------------------------ Menu keys

  struct Bind
  {
    const char *cvar;
    uint32_t bits;
  };
  constexpr Bind kMenuBinds[] = {
      {"ao2_menu_key_a", 0x1000},        {"ao2_menu_key_b", 0x2000},        {"ao2_menu_key_x", 0x4000},
      {"ao2_menu_key_y", 0x8000},        {"ao2_menu_key_lb", 0x0100},       {"ao2_menu_key_rb", 0x0200},
      {"ao2_menu_key_lt", kLeftTrigger}, {"ao2_menu_key_rt", kRightTrigger},
  };
  // The SDK's binds of the keyboard's pad (mapping.toml).
  constexpr Bind kGameBinds[] = {
      {"keybind_a", 0x1000},
      {"keybind_b", 0x2000},
      {"keybind_x", 0x4000},
      {"keybind_y", 0x8000},
      {"keybind_left_shoulder", 0x0100},
      {"keybind_right_shoulder", 0x0200},
      {"keybind_lstick_press", 0x0040},
      {"keybind_rstick_press", 0x0080},
      {"keybind_back", 0x0020},
      {"keybind_start", 0x0010},
      {"keybind_dpad_up", 0x0001},
      {"keybind_dpad_down", 0x0002},
      {"keybind_dpad_left", 0x0004},
      {"keybind_dpad_right", 0x0008},
      {"keybind_left_trigger", kLeftTrigger},
      {"keybind_right_trigger", kRightTrigger},
  };
  Keys g_menu_keys[std::size(kMenuBinds)], g_game_keys[std::size(kGameBinds)];
  std::atomic<bool> g_layer{false};
  bool g_armed[256] = {}; // a layer key let go since the menu came up (game thread)

  // The menus' keys onto the pad (p: the XINPUT_STATE).
  void ApplyMenuKeys(uint8_t *p)
  {
    bool on = REXCVAR_GET(ao2_menu_keys) && ao2::menumouse::MenuUp();
    bool start = on && !g_layer.load(std::memory_order_relaxed);
    g_layer.store(on, std::memory_order_relaxed);
    if (!on)
    {
      return;
    }
    bool layer_vk[256] = {};
    for (size_t i = 0; i < std::size(kMenuBinds); ++i)
    {
      for (const auto &combo : g_menu_keys[i].Combos(rex::cvar::GetFlagByName(kMenuBinds[i].cvar)))
      {
        layer_vk[combo.back()] = combo.back() != VK_ESCAPE; // Esc is menu_mouse.cpp's
      }
    }
    for (int vk = 0; vk < 256; ++vk)
    {
      bool held = layer_vk[vk] && ao2::menu::KeyHeld(vk);
      if (start || !held)
      {
        g_armed[vk] = !held;
      }
    }
    auto ours = [&](const std::vector<int> &combo) { return layer_vk[combo.back()] && g_armed[combo.back()]; };

    uint32_t add = 0, strip = 0;
    for (size_t i = 0; i < std::size(kMenuBinds); ++i)
    {
      for (const auto &combo : g_menu_keys[i].Combos(rex::cvar::GetFlagByName(kMenuBinds[i].cvar)))
      {
        if (ours(combo) && Keys::ComboHeld(combo))
        {
          add |= kMenuBinds[i].bits;
        }
      }
    }
    // A game bind held only through the layer's keys is let go.
    for (size_t i = 0; i < std::size(kGameBinds); ++i)
    {
      bool inside = false, outside = false;
      for (const auto &combo : g_game_keys[i].Combos(rex::cvar::GetFlagByName(kGameBinds[i].cvar)))
      {
        if (Keys::ComboHeld(combo))
        {
          (ours(combo) ? inside : outside) = true;
        }
      }
      if (inside && !outside)
      {
        strip |= kGameBinds[i].bits;
      }
    }
    uint16_t buttons = uint16_t(p[4] << 8 | p[5]);
    buttons = uint16_t((buttons & ~strip) | add);
    p[4] = uint8_t(buttons >> 8);
    p[5] = uint8_t(buttons);
    if (strip & kLeftTrigger)
    {
      p[6] = 0;
    }
    if (strip & kRightTrigger)
    {
      p[7] = 0;
    }
    if (add & kLeftTrigger)
    {
      p[6] = 0xFF;
    }
    if (add & kRightTrigger)
    {
      p[7] = 0xFF;
    }
  }
} // namespace

namespace ao2::shooterkeys
{
  bool MenuLayer()
  {
    return g_layer.load(std::memory_order_relaxed);
  }

  void Attach(rex::ui::Window *window)
  {
    if (!window || g_hwnd)
    {
      return;
    }
    g_hwnd = static_cast<HWND>(window->GetNativeWindowHandle());
    window->AddInputListener(&g_listener, 32);
  }

  void Apply(uint8_t *state)
  {
    if (!g_hwnd || GetForegroundWindow() != g_hwnd)
    {
      g_walking = g_aiming = false;
      g_walk_down = g_aim_down = false;
      g_layer.store(false, std::memory_order_relaxed);
      std::lock_guard lock(g_mutex);
      g_notches.clear();
      g_scroll = 0;
      return;
    }
    // In split-screen the other camera can keep turning under the shop.
    bool in_game = (ao2::mp::IsVersus() || ao2::mouse::PlayerInControl()) && !ao2::menumouse::MenuUp();
    Move(state, in_game);
    Aim(state, in_game);
    ApplyMenuKeys(state);
    if (ao2::mp::IsVersus() && !in_game)
    {
      std::lock_guard lock(g_mutex);
      g_notches.clear();
      g_scroll = 0;
      g_tap_active = false;
      return;
    }
    uint32_t tap = WheelTap(in_game);
    if (tap & 0xFFFF)
    {
      uint16_t buttons = uint16_t(state[4] << 8 | state[5]) | uint16_t(tap);
      state[4] = uint8_t(buttons >> 8);
      state[5] = uint8_t(buttons);
    }
    if (tap & kLeftTrigger)
    {
      state[6] = 0xFF;
    }
    if (tap & kRightTrigger)
    {
      state[7] = 0xFF;
    }
  }
} // namespace ao2::shooterkeys
