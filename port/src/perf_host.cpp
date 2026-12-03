// perf_host.cpp - The port's own ImGui layers over the picture.
//
// Native renderer only: each layer is an ImGuiDrawer of our own that records
// into one of the renderer's overlay layers (gpu/native/overlay.h); each
// present asks for the next ImGui frame on the UI thread.
//
// - The frame rate overlay (perf_overlay.cpp), notices (SetNotice) and the
//   achievement toast (SetToast, achievements.cpp): a
//   drawer that is no input listener (it would capture the mouse on clicks),
//   so they take no input. F2 (ao2_fps_overlay_key) switches off / FPS /
//   detailed.
// - Port windows (OpenWindow; the players window of coop_invite.cpp, the F1
//   debug menu of debug_menu.cpp): a
//   drawer with input. While one is open the game gets no input: the input
//   system's active callback is false (pads and keyboard are neutral, and the
//   keyboard/mouse driver releases the mouse, so the cursor works in the
//   window), and a listener under ImGui's keeps key presses and mouse
//   movement from the cutscene skip listener. Key releases still pass, so no
//   key stays held. The port's own key readers (menu_mouse.cpp, action_keys.cpp,
//   shooter_keys.cpp poll the keyboard and the mouse buttons) go through
//   KeyHeld: nothing while a window is open, and a key or button held when
//   the last window closes (the Esc or the click that closed it) stays
//   nothing until let go - its auto repeat included.
//
// In the first game's port this lives in debug_menu.cpp, next to the debug
// menu; here the menu (debug_menu.cpp) is one of the port windows.
#include "perf_host.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include <windows.h>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/input/input_system.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/presenter.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/windowed_app_context.h>

#include "coop.h"
#include "coop_invite.h"
#include "cutscene_skip.h"
#include "debug_menu.h"
#include "game_language.h"
#include "gpu/native/overlay.h"
#include "keyboard_prompts.h"
#include "perf_overlay.h"
#include "subtitles.h"
#include "ui_theme.h"

REXCVAR_DECLARE(std::string, ao2_players_key);
REXCVAR_DECLARE(std::string, ao2_invite_accept_key);
REXCVAR_DECLARE(std::string, ao2_debug_menu_key);

REXCVAR_DEFINE_STRING(ao2_fps_overlay_key, "F2", "GPU",
                      "Key that switches the frame rate overlay (off, FPS, detailed); empty = none");

namespace
{
  rex::ui::Window *g_window = nullptr;
  // The frame rate overlay's and the notice's layer.
  std::unique_ptr<rex::ui::ImmediateDrawer> g_immediate;
  std::unique_ptr<rex::ui::ImmediateTexture> g_enter_glyph;
  std::unique_ptr<rex::ui::ImGuiDrawer> g_drawer;
  std::unique_ptr<rex::ui::ImGuiDialog> g_dialog; // UI thread
  // The port windows' layer.
  std::unique_ptr<rex::ui::ImmediateDrawer> g_menu_immediate;
  std::unique_ptr<rex::ui::ImGuiDrawer> g_menu_drawer;
  // UI frames are wanted / one is queued to the UI thread.
  std::atomic<bool> g_frames_wanted{false}, g_frame_queued{false};
  // Open port windows (modal) and the notice.
  std::atomic<int> g_modal{0};
  std::mutex g_notice_mutex;
  std::function<bool()> g_notice; // under g_notice_mutex
  std::function<bool()> g_toast;  // under g_notice_mutex (SetToast)
  uint64_t g_notice_gen = 0, g_toast_gen = 0; // under g_notice_mutex: each set
  std::atomic<bool> g_notice_on{false}; // either of them

  // The game gets no input: a port window is open.
  bool Blocking()
  {
    return g_modal.load(std::memory_order_relaxed) > 0;
  }

  // The thread reads the pads for a port window (ao2::menu::ReadPadsHere):
  // the drivers' active callback lets that read through.
  thread_local bool t_window_reads_pads = false;

  // Keys and mouse buttons (virtual keys) pressed for a port window: the game
  // does not see them until they are let go (KeyHeld, InputBlocker).
  std::atomic<bool> g_swallowed[256];

  bool AsyncHeld(int vk)
  {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
  }

  // UI thread: the last window closed; whatever is held now was for it.
  void SwallowHeld()
  {
    for (int vk = 1; vk < 256; ++vk)
    {
      if (AsyncHeld(vk))
      {
        g_swallowed[vk] = true;
      }
    }
  }

  // UI thread: draws the notice (SetNotice), then the toast (SetToast); clears
  // each once it is over, unless it was set again meanwhile.
  void DrawNotice()
  {
    struct Slot
    {
      std::function<bool()> *draw;
      uint64_t *gen;
    };
    for (Slot slot : {Slot{&g_notice, &g_notice_gen}, Slot{&g_toast, &g_toast_gen}})
    {
      std::function<bool()> draw;
      uint64_t gen;
      {
        std::lock_guard lock(g_notice_mutex);
        draw = *slot.draw;
        gen = *slot.gen;
      }
      if (draw && !draw())
      {
        std::lock_guard lock(g_notice_mutex);
        if (*slot.gen == gen)
        {
          *slot.draw = nullptr;
        }
        g_notice_on = g_notice != nullptr || g_toast != nullptr;
      }
    }
  }

  void DrawNetworkStats()
  {
    if (!ao2::coop::NetworkStatsActive())
      return;

    const bool russian = ao2::lang::Russian();
    const float right = ImGui::GetIO().DisplaySize.x - 8.0f;
    ImGui::SetNextWindowPos(ImVec2(right, 8.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.75f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##coop_network_stats", nullptr, flags))
    {
      const int ping = ao2::invite::PartnerPingMs();
      const char *label = russian ? "Пинг" : "Ping";
      if (ping >= 0)
        ImGui::Text("%s  %d %s", label, ping, russian ? "мс" : "ms");
      else
        ImGui::Text("%s  —", label);
      const uint32_t desyncs = ao2::coop::DesyncCount();
      const ImVec4 color = desyncs ? ImVec4(1.0f, 0.65f, 0.44f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Text);
      ImGui::TextColored(color, "%s  %u", russian ? "Рассинхроны" : "Desyncs", desyncs);
    }
    ImGui::End();
  }

  const char *CutsceneSkipLabel(std::string_view language)
  {
    if (language == "ru") return "Пропустить";
    if (language == "fr") return "Passer";
    if (language == "de") return "Überspringen";
    if (language == "es") return "Saltar";
    if (language == "it") return "Salta";
    return "Skip";
  }

  void DrawCutscenePrompt(float progress, const char *label, ImTextureID enter_glyph)
  {
    using namespace ao2::ui;
    const auto *vp = ImGui::GetMainViewport();
    const float s = Scale();
    const float center = vp->Pos.x + vp->Size.x - 118.0f * s;
    const float bottom = vp->Pos.y + vp->Size.y - 36.0f * s;
    auto *dl = ImGui::GetForegroundDrawList();
    const auto title_size = TextSize(FontKind::kDisplaySmall, label);
    const ImVec2 title(center - title_size.x * 0.5f, bottom - 75.0f * s);
    Text(dl, FontKind::kDisplaySmall, {title.x + s, title.y + s}, IM_COL32(0, 0, 0, 255), label);
    Text(dl, FontKind::kDisplaySmall, title, kWhite, label);

    const ImVec2 key_min(center - 19.0f * s, bottom - 48.0f * s);
    const ImVec2 key_max(center + 19.0f * s, bottom - 10.0f * s);
    if (enter_glyph)
      dl->AddImage(enter_glyph, key_min, key_max);

    const ImVec2 bar_min(center - 20.0f * s, bottom - 4.0f * s);
    const ImVec2 bar_max(center + 20.0f * s, bottom);
    dl->AddRectFilled({bar_min.x - s, bar_min.y - s}, {bar_max.x + s, bar_max.y + s}, IM_COL32(0, 0, 0, 220));
    dl->AddRectFilled(bar_min, bar_max, IM_COL32(112, 112, 112, 255));
    if (progress > 0.0f)
      dl->AddRectFilled(bar_min, {bar_min.x + (bar_max.x - bar_min.x) * progress, bar_max.y}, kWhite);
  }

  class PerfDialog final : public rex::ui::ImGuiDialog
  {
  public:
    explicit PerfDialog(rex::ui::ImGuiDrawer *drawer) : ImGuiDialog(drawer) {}

  protected:
    void OnDraw(ImGuiIO &) override
    {
      if (ao2::perf::GetMode() != ao2::perf::kOff)
      {
        ao2::perf::Draw();
      }
      DrawNetworkStats();
      ao2::subs::Draw();
      const float skip_progress = ao2::skip::PromptProgress();
      if (skip_progress >= 0.0f && !Blocking())
      {
        if (!g_enter_glyph)
        {
          constexpr int size = 96;
          auto rgba = ao2::prompts::BuildKeyGlyph("Return", size);
          g_enter_glyph = g_immediate->CreateTexture(size, size, rex::ui::ImmediateTextureFilter::kLinear, false,
                                                    rgba.data());
        }
        DrawCutscenePrompt(skip_progress, CutsceneSkipLabel(ao2::lang::Code()),
                           reinterpret_cast<ImTextureID>(g_enter_glyph.get()));
      }
      DrawNotice();
    }
  };

  // A port window (OpenWindow).
  class PortWindow;
  std::map<std::string, PortWindow *> g_windows; // UI thread

  class PortWindow final : public rex::ui::ImGuiDialog
  {
  public:
    PortWindow(rex::ui::ImGuiDrawer *drawer, std::string id, std::function<bool()> draw, bool own_escape)
        : ImGuiDialog(drawer), id_(std::move(id)), draw_(std::move(draw)), own_escape_(own_escape)
    {
      ++g_modal;
    }
    ~PortWindow() override
    {
      Forget();
    }

  protected:
    void OnDraw(ImGuiIO &) override
    {
      if (!draw_() || (!own_escape_ && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
      {
        Close();
      }
    }
    void OnClose() override { Forget(); }

  private:
    void Forget()
    {
      if (forgotten_)
      {
        return;
      }
      forgotten_ = true;
      if (--g_modal == 0)
      {
        SwallowHeld();
      }
      auto it = g_windows.find(id_);
      if (it != g_windows.end() && it->second == this)
      {
        g_windows.erase(it);
      }
    }

    std::string id_;
    std::function<bool()> draw_;
    bool own_escape_;
    bool forgotten_ = false;
  };

  // UI thread: the overlay's dialog exists while the overlay or a notice is on.
  void SyncPerfDialog()
  {
    bool on = ao2::perf::GetMode() != ao2::perf::kOff || g_notice_on.load(std::memory_order_relaxed) ||
              ao2::subs::Active() || ao2::coop::NetworkStatsActive() || ao2::skip::PromptProgress() >= 0.0f;
    if (on && !g_dialog)
    {
      g_dialog = std::make_unique<PerfDialog>(g_drawer.get());
      // Its first dialog made the drawer an input listener.
      g_window->RemoveInputListener(g_drawer.get());
    }
    else if (!on && g_dialog)
    {
      g_dialog.reset();
      ao2::gpu::overlay::Clear(ao2::gpu::overlay::kPerfLayer);
    }
  }

  using PadHotkeys = void (*)(uint32_t *, uint32_t *);

  PadHotkeys GetPadHotkeys()
  {
    static const auto read = reinterpret_cast<PadHotkeys>(
        GetProcAddress(GetModuleHandleW(L"rexruntime.dll"), "rex_input_pad_hotkeys"));
    return read;
  }

  void PollPadHotkeys()
  {
    static uint32_t previous_chord = 0;
    static bool was_focused = false;
    auto read = GetPadHotkeys();
    if (!read || !g_window->HasFocus())
    {
      was_focused = false;
      return;
    }

    uint32_t start = 0, chord = 0;
    ao2::menu::ReadPadsHere(true);
    read(&start, &chord);
    ao2::menu::ReadPadsHere(false);
    if (was_focused && (chord & ~previous_chord))
      ao2::debug::Toggle();
    previous_chord = chord;
    was_focused = true;
  }

  bool FrameWanted()
  {
    return g_frames_wanted.load(std::memory_order_relaxed) || ao2::perf::GetMode() != ao2::perf::kOff ||
           g_notice_on.load(std::memory_order_relaxed) || ao2::subs::Active() || ao2::coop::NetworkStatsActive() ||
           ao2::skip::PromptProgress() >= 0.0f;
  }

  // UI thread: poll the pads and draw the layers that are active.
  void DrawFrame()
  {
    g_frame_queued = false;
    static std::chrono::steady_clock::time_point next_poll;
    auto now = std::chrono::steady_clock::now();
    if (now >= next_poll)
    {
      next_poll = now + std::chrono::milliseconds(16);
      PollPadHotkeys();
    }
    if (!FrameWanted())
    {
      return;
    }
    SyncPerfDialog();
    rex::ui::AppUIDrawContext context(g_window->GetActualPhysicalWidth(), g_window->GetActualPhysicalHeight());
    if (g_dialog)
    {
      g_drawer->Draw(context);
    }
    if (g_menu_drawer->HasDialogs())
    {
      g_menu_drawer->Draw(context);
    }
    if (!g_menu_drawer->HasDialogs())
    {
      ao2::gpu::overlay::Clear(ao2::gpu::overlay::kMenuLayer);
    }
    g_frames_wanted = g_dialog || g_menu_drawer->HasDialogs() || g_notice_on;
  }

  // At each present (GPU thread).
  void RequestFrame()
  {
    static std::chrono::steady_clock::time_point next_poll;
    auto now = std::chrono::steady_clock::now();
    bool poll_due = GetPadHotkeys() && now >= next_poll;
    if ((!poll_due && !FrameWanted()) || g_frame_queued.exchange(true))
    {
      return;
    }
    if (poll_due)
    {
      next_poll = now + std::chrono::milliseconds(16);
    }
    if (!g_window->app_context().CallInUIThreadDeferred(DrawFrame))
    {
      g_frame_queued = false;
    }
  }

  // Above ImGui (64): the debug menu's key, the frame rate overlay's and the
  // invite keys.
  class KeyListener final : public rex::ui::WindowInputListener
  {
  public:
    void OnKeyDown(rex::ui::KeyEvent &e) override
    {
      if (IsKey(e, REXCVAR_GET(ao2_debug_menu_key)))
      {
        e.set_handled(true);
        if (!e.prev_state())
        {
          ao2::debug::Toggle();
        }
      }
      else if (IsKey(e, REXCVAR_GET(ao2_fps_overlay_key)))
      {
        e.set_handled(true);
        if (!e.prev_state())
        {
          ao2::perf::CycleMode();
        }
      }
      else if (IsKey(e, REXCVAR_GET(ao2_players_key)))
      {
        e.set_handled(true);
        if (!e.prev_state())
        {
          ao2::invite::TogglePlayers();
        }
      }
      else if (IsKey(e, REXCVAR_GET(ao2_invite_accept_key)) && ao2::invite::HasPendingInvite())
      {
        e.set_handled(true);
        if (!e.prev_state())
        {
          ao2::invite::AcceptPendingInvite();
        }
      }
    }

  private:
    static bool IsKey(const rex::ui::KeyEvent &e, const std::string &key)
    {
      return !key.empty() && e.virtual_key() == rex::ui::ParseVirtualKey(key);
    }
  };

  // Under ImGui (64), above the cutscene skip (33) and the input drivers (0):
  // nothing but key releases gets past an open window.
  class InputBlocker final : public rex::ui::WindowInputListener
  {
  public:
    void OnKeyDown(rex::ui::KeyEvent &e) override
    {
      int vk = int(e.virtual_key()) & 0xFF;
      if (Blocking())
      {
        g_swallowed[vk] = true;
      }
      else if (!e.prev_state())
      {
        g_swallowed[vk] = false; // a new press (its release went elsewhere)
      }
      e.set_handled(g_swallowed[vk].load(std::memory_order_relaxed));
    }
    void OnKeyUp(rex::ui::KeyEvent &e) override { g_swallowed[int(e.virtual_key()) & 0xFF] = false; }
    void OnKeyChar(rex::ui::KeyEvent &e) override { e.set_handled(Blocking()); }
    void OnMouseDown(rex::ui::MouseEvent &e) override { e.set_handled(Blocking()); }
    void OnMouseMove(rex::ui::MouseEvent &e) override { e.set_handled(Blocking()); }
    void OnMouseWheel(rex::ui::MouseEvent &e) override { e.set_handled(Blocking()); }
  };

  KeyListener g_key_listener;
  InputBlocker g_input_blocker;

  // The windows' font: readable, with Cyrillic; and the theme's (ui_theme.h).
  void ConfigureMenuFonts(ImFontAtlas *atlas)
  {
    static const ImWchar kRanges[] = {
        0x0020, 0x00FF, // Basic Latin, Latin-1
        0x0400, 0x04FF, // Cyrillic
        0x2010, 0x205E, // punctuation
        0,
    };
    const char *kFont = "C:\\Windows\\Fonts\\segoeui.ttf";
    std::error_code ec;
    if (std::filesystem::exists(kFont, ec))
    {
      ImFontConfig config;
      config.OversampleH = 2;
      config.OversampleV = 1;
      if (ImFont *font = atlas->AddFontFromFileTTF(kFont, 18.0f, &config, kRanges))
      {
        ImGui::GetIO().FontDefault = font;
      }
    }
    ao2::ui::AddFonts(atlas);
  }
} // namespace

namespace ao2::perf
{
  void Attach(rex::ui::Window *window, rex::input::InputSystem *input)
  {
    if (!window || g_window)
    {
      return;
    }
    g_window = window;
    g_menu_immediate = ao2::gpu::overlay::CreateImmediateDrawer(ao2::gpu::overlay::kMenuLayer);
    g_menu_drawer = std::make_unique<rex::ui::ImGuiDrawer>(window, 64, ConfigureMenuFonts);
    g_menu_drawer->SetPresenterAndImmediateDrawer(nullptr, g_menu_immediate.get());
    g_immediate = ao2::gpu::overlay::CreateImmediateDrawer(ao2::gpu::overlay::kPerfLayer);
    g_drawer = std::make_unique<rex::ui::ImGuiDrawer>(window, 63, ao2::perf::ConfigureFonts);
    g_drawer->SetPresenterAndImmediateDrawer(nullptr, g_immediate.get());
    ao2::gpu::overlay::SetFrameRequest(RequestFrame);
    window->AddInputListener(&g_key_listener, 100);
    window->AddInputListener(&g_input_blocker, 48);

    if (input)
    {
      // Replaces the SDK's callback (window focus).
      input->SetActiveCallback([window]() { return window->HasFocus() && (!Blocking() || t_window_reads_pads); });
    }
  }
} // namespace ao2::perf

namespace ao2::menu
{
  void ReadPadsHere(bool on) { t_window_reads_pads = on; }

  bool IsOpen()
  {
    return Blocking();
  }

  bool KeyHeld(int vk)
  {
    vk &= 0xFF;
    bool held = AsyncHeld(vk);
    if (Blocking())
    {
      if (held)
      {
        g_swallowed[vk] = true;
      }
      return false;
    }
    if (g_swallowed[vk].load(std::memory_order_relaxed))
    {
      if (held)
      {
        return false;
      }
      g_swallowed[vk] = false;
    }
    return held;
  }

  void OpenWindow(const std::string &id, std::function<bool()> draw, bool own_escape)
  {
    if (!g_window)
    {
      return;
    }
    g_window->app_context().CallInUIThreadDeferred([id, draw = std::move(draw), own_escape]() mutable {
      auto it = g_windows.find(id);
      if (it != g_windows.end())
      {
        delete it->second; // forgets itself
      }
      g_windows[id] = new PortWindow(g_menu_drawer.get(), id, std::move(draw), own_escape);
      g_frames_wanted = true;
    });
  }

  void CloseWindow(const std::string &id)
  {
    if (!g_window)
    {
      return;
    }
    g_window->app_context().CallInUIThreadDeferred([id]() {
      auto it = g_windows.find(id);
      if (it != g_windows.end())
      {
        delete it->second;
        if (!g_menu_drawer->HasDialogs())
        {
          ao2::gpu::overlay::Clear(ao2::gpu::overlay::kMenuLayer);
        }
      }
    });
  }

  void SetNotice(std::function<bool()> draw)
  {
    std::lock_guard lock(g_notice_mutex);
    g_notice = std::move(draw);
    ++g_notice_gen;
    g_notice_on = g_notice != nullptr || g_toast != nullptr;
  }

  void SetToast(std::function<bool()> draw)
  {
    std::lock_guard lock(g_notice_mutex);
    g_toast = std::move(draw);
    ++g_toast_gen;
    g_notice_on = g_notice != nullptr || g_toast != nullptr;
  }

  rex::ui::ImmediateDrawer *NoticeImmediateDrawer()
  {
    return g_immediate.get();
  }
} // namespace ao2::menu
