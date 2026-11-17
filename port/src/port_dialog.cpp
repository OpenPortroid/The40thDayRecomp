// port_dialog.cpp - A small modal question in the F1 menu's look.
//
// The port's stand-in for the game's popups (menu_mouse.cpp asks the game for
// its own first): the game darkened behind, a rounded sheet with a soft
// shadow, a red sheen at its top and a hairline (debug_menu.cpp's sheet), a
// title, a few lines, one or two buttons with the keys beside them.
//
// It closes on the release of a press made while it is open: the A that
// opened it is still held then, and a closing press must not reach the menu
// under it (which would open it again). Keys: A / Enter / Space are the red
// button; B / Esc the other one (or the red one when there is no other);
// Start the red one. Pads are read straight from XInput: while a port window
// is open the game's pads are neutral and ImGui has no pad.
#include "port_dialog.h"

#include "game_language.h"
#include "perf_host.h"
#include "ui_theme.h"

#include <windows.h>

#include <algorithm>
#include <initializer_list>
#include <memory>

#include <imgui.h>

namespace
{
  enum : WORD
  {
    kPadA = 0x1000,
    kPadB = 0x2000,
    kPadStart = 0x0010,
  };

  WORD PadButtons()
  {
    using GetState = DWORD(WINAPI *)(DWORD, void *);
    static GetState get = []() -> GetState {
      for (const wchar_t *dll : {L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll"})
      {
        if (HMODULE m = LoadLibraryW(dll))
        {
          return reinterpret_cast<GetState>(GetProcAddress(m, "XInputGetState"));
        }
      }
      return nullptr;
    }();
    struct
    {
      DWORD packet;
      WORD buttons;
      BYTE rest[10];
    } state = {};
    WORD all = 0;
    for (DWORD user = 0; get && user < 4; ++user)
    {
      if (get(user, &state) == ERROR_SUCCESS)
      {
        all |= state.buttons;
      }
    }
    return all;
  }

  class Dialog
  {
  public:
    explicit Dialog(ao2::dialog::Spec spec) : spec_(std::move(spec)) {}

    bool Draw()
    {
      namespace ui = ao2::ui;
      using ui::FontKind;
      double now = ImGui::GetTime();
      if (start_ < 0.0)
      {
        start_ = now;
        pad_prev_ = PadButtons();
      }
      float since = float(now - start_);
      float a = ui::EaseOutCubic(since / 0.25f);
      if (closing_ >= 0.0)
      {
        float c = float(now - closing_) / 0.2f;
        if (c >= 1.0f)
        {
          if (spec_.done)
          {
            auto done = std::move(spec_.done);
            spec_.done = nullptr;
            done(result_);
          }
          return false;
        }
        a *= 1.0f - ui::EaseOutCubic(c);
      }
      bool live = closing_ < 0.0;
      bool two = !spec_.cancel.empty();
      float s = ui::Scale();

      // Presses seen while open, taken on their release.
      WORD pad = PadButtons();
      for (WORD button : {kPadA, kPadStart, kPadB})
      {
        if (pad & ~pad_prev_ & button)
        {
          pad_pressed_ |= button;
        }
        if ((pad_pressed_ & button) && !(pad & button))
        {
          Close(now, button != kPadB || !two);
        }
      }
      pad_prev_ = pad;
      for (ImGuiKey key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space, ImGuiKey_Escape})
      {
        if (ImGui::IsKeyPressed(key, false))
        {
          pressed_keys_.push_back(key);
        }
        if (std::find(pressed_keys_.begin(), pressed_keys_.end(), key) != pressed_keys_.end() &&
            ImGui::IsKeyReleased(key))
        {
          Close(now, key != ImGuiKey_Escape || !two);
        }
      }

      const ImGuiViewport *vp = ImGui::GetMainViewport();
      ImGui::SetNextWindowPos(vp->Pos);
      ImGui::SetNextWindowSize(vp->Size);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
      ImGui::Begin("##port_dialog", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
      ImGui::PopStyleVar(2);
      ImDrawList *dl = ImGui::GetWindowDrawList();

      // The game darkened behind.
      {
        ImVec2 p0 = vp->Pos, p1(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
        float band = vp->Size.y * 0.32f;
        dl->AddRectFilled(p0, p1, ui::Fade(ui::kInk, 0.62f * a));
        ImU32 edge = ui::Fade(ui::kInk, 0.34f * a), none = ui::Fade(ui::kInk, 0.0f);
        dl->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + band), edge, edge, none, none);
        dl->AddRectFilledMultiColor(ImVec2(p0.x, p1.y - band), p1, none, none, edge, edge);
      }

      const float pad_x = 32.0f * s, r = 24.0f * s, gap = 10.0f * s;
      ImVec2 ts = ui::CapsSize(FontKind::kTitle, spec_.title.c_str());
      float text_w = ts.x;
      for (const std::string &line : spec_.lines)
      {
        text_w = std::max(text_w, ui::TextSize(FontKind::kBody, line.c_str()).x);
      }
      float body_h = ui::FontSize(FontKind::kBody) * 1.45f;
      ImVec2 bsize(160.0f * s, 42.0f * s);
      float pw = std::min(std::max(text_w, 460.0f * s) + 2.0f * pad_x, vp->Size.x - 40.0f * s);
      float ph = pad_x + ts.y + 18.0f * s + float(spec_.lines.size()) * body_h + 24.0f * s + bsize.y + pad_x;
      ImVec2 center = vp->GetCenter();
      float x0 = center.x - pw * 0.5f, y0 = center.y - ph * 0.5f + (1.0f - a) * 30.0f * s;
      float x1 = x0 + pw, y1 = y0 + ph;
      for (int k = 1; k <= 12; ++k)
      {
        float o = float(k) * 2.0f * s;
        dl->AddRect(ImVec2(x0 - o, y0 - o + 6.0f * s), ImVec2(x1 + o, y1 + o + 6.0f * s),
                    ui::Fade(ui::kInk, 0.05f * (1.0f - float(k) / 13.0f) * a), r + o, ImDrawFlags_None, 2.0f * s);
      }
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), ui::Fade(ui::kPanel, 0.96f * a), r);
      constexpr int kSheenLayers = 24;
      for (int k = 1; k <= kSheenLayers; ++k)
      {
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + r + (110.0f * s - r) * float(k) / float(kSheenLayers)),
                          ui::Fade(ui::kAccent, 0.05f * a / float(kSheenLayers)), r, ImDrawFlags_RoundCornersTop);
      }
      dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), ui::Fade(ui::kWhite, 0.12f * a), r, ImDrawFlags_None, 1.0f * s);

      float x = x0 + pad_x, y = y0 + pad_x;
      ui::Caps(dl, FontKind::kTitle, ImVec2(x, y), ui::Fade(ui::kText, a), spec_.title.c_str());
      y += ts.y + 8.0f * s;
      dl->AddLine(ImVec2(x, y), ImVec2(x1 - pad_x, y), ui::Fade(ui::kWhite, 0.10f * a), 1.0f * s);
      y += 10.0f * s;
      for (size_t i = 0; i < spec_.lines.size(); ++i)
      {
        bool muted = spec_.lines.size() >= 3 && i + 1 == spec_.lines.size();
        ui::Text(dl, FontKind::kBody, ImVec2(x, y), ui::Fade(muted ? ui::kMuted : ui::kText, a),
                 spec_.lines[i].c_str());
        y += body_h;
      }
      y += 24.0f * s;

      // The buttons at the right, the red one last; the keys at the left.
      ImVec2 ok_pos(x1 - pad_x - bsize.x, y);
      if (ui::Button("dialog_ok", ok_pos, bsize, spec_.ok.c_str(), ui::ButtonStyle::kPrimary, live, a))
      {
        Close(now, true);
      }
      if (two && ui::Button("dialog_cancel", ImVec2(ok_pos.x - gap - bsize.x, y), bsize, spec_.cancel.c_str(),
                            ui::ButtonStyle::kOutline, live, a))
      {
        Close(now, false);
      }
      bool ru = ao2::lang::Russian();
      float kh = 24.0f * s;
      float ky = y + (bsize.y - kh) * 0.5f;
      float kx = x;
      auto hint = [&](std::initializer_list<const char *> keys, const char *what) {
        for (const char *key : keys)
        {
          kx += ui::KeyCap(dl, ImVec2(kx, ky), kh, key, a) + 6.0f * s;
        }
        ui::Text(dl, FontKind::kSmall, ImVec2(kx + 2.0f * s, ky + (kh - ui::FontSize(FontKind::kSmall)) * 0.5f),
                 ui::Fade(ui::kMuted, a), what);
        kx += ui::TextSize(FontKind::kSmall, what).x + 18.0f * s;
      };
      if (two)
      {
        hint({"A", "Enter"}, ru ? "да" : "yes");
        hint({"B", "Esc"}, ru ? "нет" : "no");
      }
      else
      {
        hint({"A", "Enter", "Esc"}, ru ? "закрыть" : "close");
      }

      ImGui::End();
      return true;
    }

  private:
    void Close(double now, bool ok)
    {
      if (closing_ < 0.0)
      {
        closing_ = now;
        result_ = ok;
      }
    }

    ao2::dialog::Spec spec_;
    double start_ = -1.0, closing_ = -1.0;
    bool result_ = false;
    WORD pad_prev_ = 0, pad_pressed_ = 0;
    std::vector<ImGuiKey> pressed_keys_;
  };
} // namespace

namespace ao2::dialog
{
  void Show(const std::string &id, Spec spec)
  {
    auto dialog = std::make_shared<Dialog>(std::move(spec));
    ao2::menu::OpenWindow(id, [dialog]() { return dialog->Draw(); }, /*own_escape=*/true);
  }
} // namespace ao2::dialog
