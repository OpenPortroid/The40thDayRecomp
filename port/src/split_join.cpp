// split_join.cpp - The campaign's split-screen: who plays with what.
//
// Campaign Mode (AO3Screens.F02_Campaign) has Solo, Split-Screen Co-op
// ("Кооператив на одном экране"), the private and the public online co-op. The
// game wants two signed-in players for split-screen (NeedTwoPlayers_Message)
// and then lets player 2 join on the character selection with A (F15,
// AO3FrontEnd's Join).
//
// As in the first game's port, A on the split-screen item opens a window
// instead of reaching the game (menu_mouse.cpp keeps it): player 1 presses
// anything on their device, then player 2. A key or a mouse button is the
// keyboard and the mouse, a gamepad button that gamepad (rexruntime's
// rex_input_pressed_pads, ordinals as the runtime numbers them). Esc or B takes
// the last player out, with nobody in it closes the window and Campaign Mode
// stays. With both in, the runtime gives each player their device
// (rex_input_split_players: player 2 is signed in once they have one, the
// runtime looks at the devices every 250 ms), and a moment later player 1's
// poll does what the screen does on player 2's A (StartDue: controller id,
// gameMode splitscreen, the save screen), so the game's join prompt never
// comes up. A device nobody
// pressed plays nobody.
//
// The devices go back to the usual assignment on the main menu (Back out of
// Campaign Mode, the end of the game's session).
//
// The item is found by its label ("Split-Screen Co-op"; "Кооператив на одном
// экране", the game's CP1251 text on Latin-1 code points): the highlight
// group's order need not be the screen's (taken as the second control, the
// first test ended in the online lobby). Every A there logs the labels. ao2_split_item overrides with a place in the group.
#include "split_join.h"

#include "game_language.h"
#include "perf_host.h"
#include "ui_theme.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(ao2_split_window, true, "Input",
                    "Campaign Mode's split-screen item opens a window where each player presses a button on their "
                    "own device (the keyboard or a gamepad)");
REXCVAR_DEFINE_INT32(ao2_split_item, -1, "Input",
                     "The split-screen item's place in Campaign Mode's highlight group; -1: found by its label");

namespace
{
  namespace ui = ao2::ui;
  using ui::FontKind;
  using Clock = std::chrono::steady_clock;

  constexpr uint32_t kNoUser = 0xFFFFFFFFu;
  constexpr double kGrace = 0.35;   // the press that chose the item is no press here
  constexpr double kDoneShow = 0.6; // both in: the window stays a moment
  constexpr auto kSignInWait = std::chrono::milliseconds(700); // player 2 signed in before the game asks

  std::atomic<bool> g_window_open{false};
  std::atomic<bool> g_active{false}; // the players have the devices they pressed on
  // The split-screen start (steady clock ns): not before g_inject_from, given
  // up at g_inject_deadline (StartDue).
  std::atomic<int64_t> g_inject_from{0}, g_inject_deadline{0};
  // Every new press is logged until then (steady clock ns; Diagnose).
  std::atomic<int64_t> g_diagnose_until{0};

  const char *Tr(const char *en, const char *ru) { return ao2::lang::Russian() ? ru : en; }

  template <typename Fn>
  Fn Runtime(const char *name)
  {
    HMODULE runtime = GetModuleHandleW(L"rexruntime.dll");
    return runtime ? reinterpret_cast<Fn>(GetProcAddress(runtime, name)) : nullptr;
  }

  bool SplitPlayers(uint32_t on, uint32_t keyboard_user, uint32_t p1_pads, uint32_t p2_pads)
  {
    using Fn = void (*)(uint32_t, uint32_t, uint32_t, uint32_t);
    static Fn fn = Runtime<Fn>("rex_input_split_players");
    if (fn)
    {
      fn(on, keyboard_user, p1_pads, p2_pads);
    }
    return fn != nullptr;
  }

  void RestoreDevices()
  {
    if (g_active.exchange(false))
    {
      // Signing player 2 out here would take the front end to the title
      // screen. Keep the profile signed in on the empty device instead.
      SplitPlayers(2, 0, 0xFFFFFFFFu, 0);
      g_diagnose_until = (Clock::now() + std::chrono::seconds(60)).time_since_epoch().count();
      REXLOG_INFO("split_join: player 1 has every device again (player 2 stays signed in)");
    }
    g_inject_from = 0;
  }

  uint32_t PressedPads(uint32_t *back)
  {
    using Fn = uint32_t (*)(uint32_t *);
    static Fn fn = Runtime<Fn>("rex_input_pressed_pads");
    *back = 0;
    ao2::menu::ReadPadsHere(true);
    uint32_t pressed = fn ? fn(back) : 0;
    ao2::menu::ReadPadsHere(false);
    return pressed;
  }

  uint32_t Gamepads()
  {
    using Fn = uint32_t (*)();
    static Fn fn = Runtime<Fn>("rex_input_gamepads");
    return fn ? fn() : 0;
  }

  // A key or mouse button went down this frame. Esc is the window's own; Alt,
  // Tab and the Windows keys leave the game.
  bool KeyboardPressed()
  {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
      return true;
    }
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_GamepadStart; ++k)
    {
      ImGuiKey key = ImGuiKey(k);
      if (key == ImGuiKey_Escape || key == ImGuiKey_Tab || key == ImGuiKey_LeftAlt || key == ImGuiKey_RightAlt ||
          key == ImGuiKey_LeftSuper || key == ImGuiKey_RightSuper)
      {
        continue;
      }
      if (ImGui::IsKeyPressed(key, false))
      {
        return true;
      }
    }
    return false;
  }

  class JoinWindow
  {
  public:
    // UI thread, inside an ImGui frame; false closes the window.
    bool Draw()
    {
      double now = ImGui::GetTime();
      uint32_t back = 0;
      uint32_t held = PressedPads(&back);
      if (opened_ < 0.0)
      {
        opened_ = now;
        held_ = held; // the pad button that chose the item may still be down
      }
      uint32_t pressed = held & ~held_;
      back &= pressed;
      held_ = held;
      if (done_ < 0.0 && !Input(now, pressed, back))
      {
        RestoreDevices();
        REXLOG_INFO("split_join: window closed, nobody in");
        g_window_open = false;
        return false;
      }
      if (done_ >= 0.0 && now - done_ >= kDoneShow)
      {
        Finish();
        return false;
      }
      Paint(now);
      return true;
    }

  private:
    struct Slot
    {
      bool keyboard = false;
      uint32_t pad = 0;
      double at = 0.0;
    };

    bool Taken(bool keyboard, uint32_t pad) const
    {
      for (int i = 0; i < count_; ++i)
      {
        if (slots_[i].keyboard == keyboard && (keyboard || slots_[i].pad == pad))
        {
          return true;
        }
      }
      return false;
    }

    void Join(bool keyboard, uint32_t pad, double now)
    {
      if (count_ < 2 && !Taken(keyboard, pad))
      {
        slots_[count_++] = Slot{keyboard, pad, now};
      }
    }

    // False: nobody is in and the player went back.
    bool Input(double now, uint32_t pressed, uint32_t back)
    {
      if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || back)
      {
        if (count_ == 0)
        {
          return false;
        }
        --count_;
        return true;
      }
      if (now - opened_ < kGrace)
      {
        return true;
      }
      for (uint32_t rest = pressed; rest; rest &= rest - 1)
      {
        Join(false, uint32_t(std::countr_zero(rest)), now);
      }
      if (KeyboardPressed())
      {
        Join(true, 0, now);
      }
      if (count_ == 2)
      {
        done_ = now;
      }
      return true;
    }

    void Finish()
    {
      uint32_t keyboard_user = kNoUser, pads[2] = {};
      for (uint32_t i = 0; i < 2; ++i)
      {
        if (slots_[i].keyboard)
        {
          keyboard_user = i;
        }
        else
        {
          pads[i] = 1u << slots_[i].pad;
        }
      }
      bool ok = SplitPlayers(1, keyboard_user, pads[0], pads[1]);
      REXLOG_INFO("split_join: players in, keyboard user {}, pads {:X} and {:X}{}", int(keyboard_user), pads[0],
                  pads[1], ok ? "" : " (the runtime has no rex_input_split_players)");
      if (!ok)
      {
        RestoreDevices();
        g_window_open = false;
        return;
      }
      g_active = true;
      auto from = Clock::now() + kSignInWait;
      g_inject_deadline = (from + std::chrono::seconds(5)).time_since_epoch().count();
      g_inject_from = from.time_since_epoch().count();
      // Publish readiness only after the assignment and start deadline.
      g_window_open = false;
    }

    void Paint(double now)
    {
      const ImGuiViewport *vp = ImGui::GetMainViewport();
      ImGui::SetNextWindowPos(vp->Pos);
      ImGui::SetNextWindowSize(vp->Size);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      ImGui::Begin("##split_join", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
      ImGui::PopStyleVar(2);

      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float s = ui::Scale();
      const float since = float(now - opened_);
      const float a = ui::Clamp01(since / 0.2f);
      const float pulse = 0.5f + 0.5f * std::sin(float(now) * 4.0f);
      dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y), ui::Fade(ui::kInk, 0.62f * a));

      const float gap = 16.0f * s, pad = 32.0f * s, card_h = 150.0f * s, r = 24.0f * s;
      const float width = std::min(800.0f * s, vp->Size.x - 40.0f * s);
      const float panel_h = 300.0f * s;
      const ImVec2 c = vp->GetCenter();
      const ImVec2 mn(c.x - width * 0.5f, c.y - panel_h * 0.5f + (1.0f - ui::EaseOutCubic(since / 0.3f)) * 24.0f * s);
      const ImVec2 mx(mn.x + width, mn.y + panel_h);
      for (int k = 1; k <= 12; ++k)
      {
        float o = float(k) * 2.0f * s;
        dl->AddRect(ImVec2(mn.x - o, mn.y - o + 6.0f * s), ImVec2(mx.x + o, mx.y + o + 6.0f * s),
                    ui::Fade(ui::kInk, 0.05f * (1.0f - float(k) / 13.0f) * a), r + o, ImDrawFlags_None, 2.0f * s);
      }
      dl->AddRectFilled(mn, mx, ui::Fade(ui::kPanel, 0.97f * a), r);
      for (int k = 1; k <= 24; ++k)
      {
        dl->AddRectFilled(mn, ImVec2(mx.x, mn.y + r + (110.0f * s - r) * float(k) / 24.0f),
                          ui::Fade(ui::kAccent, 0.05f * a / 24.0f), r, ImDrawFlags_RoundCornersTop);
      }
      dl->AddRect(mn, mx, ui::Fade(ui::kWhite, 0.12f * a), r, ImDrawFlags_None, 1.0f * s);

      float y = mn.y + pad - 6.0f * s;
      ui::Caps(dl, FontKind::kTitle, ImVec2(mn.x + pad, y), ui::Fade(ui::kAccentLight, a),
               Tr("SPLIT-SCREEN", "РАЗДЕЛЁННЫЙ ЭКРАН"));
      y += ui::FontSize(FontKind::kTitle) + 6.0f * s;
      ui::Text(dl, FontKind::kSmall, ImVec2(mn.x + pad, y), ui::Fade(ui::kMuted, a),
               Tr("Each player presses any button on their own device: the keyboard or a gamepad.",
                  "Каждый игрок нажимает любую кнопку на своём устройстве: клавиатуре или геймпаде."));
      y += ui::FontSize(FontKind::kSmall) + 18.0f * s;

      const float card_w = (width - pad * 2.0f - gap) * 0.5f, cr = 14.0f * s;
      for (int i = 0; i < 2; ++i)
      {
        const ImVec2 cmn(mn.x + pad + float(i) * (card_w + gap), y);
        const ImVec2 cmx(cmn.x + card_w, cmn.y + card_h);
        const bool in = i < count_, current = i == count_;
        dl->AddRectFilled(cmn, cmx, ui::Fade(ui::kWhite, (in ? 0.09f : current ? 0.05f + 0.04f * pulse : 0.03f) * a), cr);
        if (current)
        {
          dl->AddRect(cmn, cmx, ui::Fade(ui::kAccent, (0.45f + 0.55f * pulse) * a), cr, ImDrawFlags_None, 1.5f * s);
        }
        else if (in)
        {
          dl->AddRectFilled(cmn, ImVec2(cmn.x + 4.0f * s, cmx.y), ui::Fade(ui::kGreen, a), cr,
                            ImDrawFlags_RoundCornersLeft);
        }
        const float tx = cmn.x + 22.0f * s;
        ui::Caps(dl, FontKind::kHeading, ImVec2(tx, cmn.y + 20.0f * s), ui::Fade(in ? ui::kAccentLight : ui::kText, a),
                 i == 0 ? Tr("PLAYER 1", "ИГРОК 1") : Tr("PLAYER 2", "ИГРОК 2"));
        const ImVec2 line(tx, cmn.y + 76.0f * s);
        if (in)
        {
          char device[96];
          if (slots_[i].keyboard)
          {
            std::snprintf(device, sizeof(device), "%s", Tr("Keyboard and mouse", "Клавиатура и мышь"));
          }
          else
          {
            std::snprintf(device, sizeof(device), Tr("Gamepad %u", "Геймпад %u"), slots_[i].pad + 1);
          }
          const float pop = ui::EaseOutBack(float(now - slots_[i].at) / 0.25f);
          const float mark = 10.0f * s;
          ui::Check(dl, ImVec2(line.x + mark, line.y + ui::FontSize(FontKind::kBody) * 0.55f), mark * 2.0f * pop,
                    2.0f * s, ui::Fade(ui::kGreen, a));
          ui::Text(dl, FontKind::kBody, ImVec2(line.x + mark * 2.0f + 10.0f * s, line.y), ui::Fade(ui::kText, a),
                   device);
        }
        else if (current)
        {
          ui::Text(dl, FontKind::kBody, line, ui::Fade(ui::kAccent, (0.65f + 0.35f * pulse) * a),
                   Tr("Press any button", "Нажмите любую кнопку"));
        }
        else
        {
          ui::Text(dl, FontKind::kBody, line, ui::Fade(ui::kMuted, 0.7f * a),
                   Tr("Waiting for player 1", "Ждём игрока 1"));
        }
      }
      y += card_h + 18.0f * s;

      // The other player's device may not be there yet.
      const bool no_device = count_ == 1 && slots_[0].keyboard && Gamepads() == 0;
      float fx = mn.x + pad;
      const float cap = ui::FontSize(FontKind::kSmall) + 8.0f * s;
      fx += ui::KeyCap(dl, ImVec2(fx, y), cap, "Esc", a) + 6.0f * s;
      fx += ui::KeyCap(dl, ImVec2(fx, y), cap, "B", a) + 8.0f * s;
      ui::Text(dl, FontKind::kSmall, ImVec2(fx, y + 4.0f * s), ui::Fade(ui::kMuted, a), Tr("Back", "Назад"));
      if (no_device)
      {
        const char *hint = Tr("Connect a gamepad for player 2.", "Подключите геймпад для игрока 2.");
        ui::Text(dl, FontKind::kSmall, ImVec2(mx.x - pad - ui::TextSize(FontKind::kSmall, hint).x, y + 4.0f * s),
                 ui::Fade(ui::kRed, a), hint);
      }
      ImGui::End();
    }

    Slot slots_[2];
    int count_ = 0;
    double opened_ = -1.0, done_ = -1.0;
    uint32_t held_ = 0;
  };
  bool Contains(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

  // F02 SplitScreen labels from Coalesced.*. Match ASCII fragments so
  // French accents survive either GFx encoding. Russian "на одном экране": its
  // CP1251 bytes on Latin-1 code points (as UTF-8) or real Cyrillic, either case.
  bool IsSplitLabel(const std::string &label)
  {
    std::string lower = label;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return Contains(lower, "split") || // English and German
           Contains(lower, "cran partag") || // French: écran partagé
           Contains(lower, "pantalla dividida") ||
           Contains(lower, "schermo condiviso") ||
           Contains(label, "\xC3\xAE\xC3\xA4\xC3\xAD\xC3\xAE\xC3\xAC") || // "odnom", CP1251 on Latin-1
           Contains(label, "\xC3\x8E\xC3\x84\xC3\x8D\xC3\x8E\xC3\x8C") || // "ODNOM", CP1251 on Latin-1
           Contains(label, "\xD0\xBE\xD0\xB4\xD0\xBD\xD0\xBE\xD0\xBC") || // "odnom", Cyrillic
           Contains(label, "\xD0\x9E\xD0\x94\xD0\x9D\xD0\x9E\xD0\x9C");   // "ODNOM", Cyrillic
  }
} // namespace

namespace ao2::split
{
  bool TakePress(int selection, const std::vector<std::string> &labels)
  {
    int split = REXCVAR_GET(ao2_split_item);
    std::string list;
    for (size_t i = 0; i < labels.size(); ++i)
    {
      list += fmt::format("{}{}=\"{}\"", i ? ", " : "", i, labels[i]);
      if (REXCVAR_GET(ao2_split_item) < 0 && IsSplitLabel(labels[i]))
      {
        split = int(i);
      }
    }
    REXLOG_INFO("split_join: A on Campaign Mode item {}, split-screen item {}; items: {}", selection, split, list);
    if (!REXCVAR_GET(ao2_split_window) || split < 0 || selection != split)
    {
      return false;
    }
    // Consume a second A during sign-in so the guest cannot start its own join prompt.
    if (g_window_open || g_inject_from.load(std::memory_order_acquire) != 0)
      return true;
    g_window_open = true;
    auto window = std::make_shared<JoinWindow>();
    ao2::menu::OpenWindow("split_join", [window]() { return window->Draw(); }, /*own_escape=*/true);
    REXLOG_INFO("split_join: the device window is open");
    return true;
  }

  void OnTopScreen(bool main_menu, bool save_screen)
  {
    static Clock::time_point since{};
    static bool reached_save = false;
    if (!g_active || g_window_open || g_inject_from.load(std::memory_order_relaxed) != 0)
    {
      reached_save = false;
      since = {};
      return;
    }
    reached_save |= save_screen;
    if (!main_menu)
    {
      since = {};
      return;
    }
    Clock::time_point now = Clock::now();
    if (since == Clock::time_point{})
    {
      since = now;
    }
    // Keep the old guard when the save screen was never observed. Once it
    // opened, a short debounce is sufficient when returning to Campaign.
    if (now - since < (reached_save ? std::chrono::milliseconds(200) : std::chrono::seconds(3)))
    {
      return;
    }
    since = {};
    reached_save = false;
    RestoreDevices();
  }

  bool Active() { return g_window_open || g_active; }

  bool ConsumeJoinA(uint32_t user, bool down)
  {
    // F02 accepts input from both controllers. The modal closes before
    // sign-in completes, so its last A can otherwise reach F02 or F13.
    static std::atomic<bool> held[2]{};
    if (user >= 2)
      return false;
    if (!down)
    {
      held[user] = false;
      return false;
    }
    if (g_window_open || g_inject_from.load(std::memory_order_acquire) != 0)
      held[user] = true;
    return held[user];
  }

  bool Playing() { return g_active; }

  bool Diagnose()
  {
    return g_active || Clock::now().time_since_epoch().count() < g_diagnose_until.load(std::memory_order_relaxed);
  }

  std::atomic<uint32_t> g_last_presser{0};

  void NotePress(uint32_t user)
  {
    if (g_last_presser.exchange(user, std::memory_order_relaxed) != user)
    {
      REXLOG_INFO("split_join: last press now player {}'s", user + 1);
    }
  }

  uint32_t LastPresser() { return g_last_presser.load(std::memory_order_relaxed); }

  bool StartDue(bool campaign)
  {
    int64_t from = g_inject_from.load(std::memory_order_acquire);
    if (!from)
      return false;
    const auto now = Clock::now().time_since_epoch().count();
    if (now < from)
    {
      return false;
    }
    if (now >= g_inject_deadline.load(std::memory_order_relaxed))
    {
      RestoreDevices();
      REXLOG_WARN("split_join: Campaign Mode was not on top within 5 s, the split-screen is not started");
      return false;
    }
    return campaign;
  }

  void Started()
  {
    g_inject_from = 0;
    REXLOG_INFO("split_join: split-screen started (player 2's controller 1, gameMode splitscreen, F13_Save)");
  }
} // namespace ao2::split
