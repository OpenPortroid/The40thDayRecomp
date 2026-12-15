#include "mp_ui.h"
#include "action_keys.h"
#include "aspect_ratio.h"
#include "shooter_keys.h"
#include "debug_menu.h"
#include "game_language.h"
#include "gpu/native/renderer.h"
#include "keyboard_prompts.h"
#include "perf_host.h"
#include "perf_overlay.h"
#include "ui_theme.h"
#include "utils.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <rex/logging.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/windowed_app_context.h>
#include <vector>
#include <windows.h>

REXCVAR_DEFINE_BOOL(ao2_mp_preview_options, false, "Debug",
                    "Preview the PC panel on the main menu");

REXCVAR_DEFINE_BOOL(ao2_mp_settings_open, false, "Debug",
                    "Open Versus settings on startup");

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using rex::cvar::GetFlagByName;
using rex::cvar::SetFlagByName;
using Mouse = rex::ui::MouseEvent;
rex::ui::Window *window;
bool russian = false;
const char *L(const char *en, const char *ru) { return russian ? ru : en; }

// Center the guest frame in the host window. Scaleform fills this frame
// with its 1280x720 stage, cropping the edges on other aspect ratios.
struct View {
  float scale, left, top;
  View(float w, float h)
      : scale(std::max(.001f, std::min(w / ao2::aspect::GuestWidth(), h / ao2::aspect::GuestHeight()))),
        left((w - 1280 * scale) / 2), top((h - 720 * scale) / 2) {}
  ImVec2 Screen(float x, float y) const {
    return {left + x * scale, top + y * scale};
  }
};
void MouseLook(bool active) {
  using Fn = void (*)(uint32_t);
  static auto set = reinterpret_cast<Fn>(GetProcAddress(
      GetModuleHandleW(L"rexruntime.dll"), "rex_input_set_mouse_look"));
  if (set)
    set(active);
}
struct Row {
  float x, y, alpha;
  unsigned vertices;
};
std::vector<Row> frame, rows;
std::mutex lock;
std::atomic<bool> visible{}, settings{};
int target = -1, selected = -1;
bool confirm{};
uint16_t pending{};
Clock::time_point deadline{}, next{}, release{}, lastMenu{};
uint16_t held = 0;
bool hovering = false;
int lastStep = -1;
constexpr uint16_t up = 1, down = 2, accept = 0x1000, back = 0x2000;
bool Main() {
  return rows.size() == 8 && rows[0].vertices == 60 && rows[5].vertices == 42;
}

void Cancel() {
  target = lastStep = -1;
  held = pending = 0;
  confirm = false;
}

bool Save() {
  std::ofstream out(utils::SettingsDir() / "versus.toml");
  for (auto key : {"ao2_native_gpu_resolution_scale", "ao2_vsync",
                   "ao2_fps_overlay", "ao2_brightness", "ao2_contrast",
                   "ao2_saturation", "ao2_sharpen", "ao2_mouse_sensitivity",
                   "ao2_mouse_invert_y", "ao2_keyboard_prompts", "audio_mute",
                   "ao2_fps_unlock", "ao2_fps_target", "ao2_anisotropy",
                   "ao2_antialiasing", "ao2_ambient_occlusion", "ao2_ambient_occlusion_half",
                   "ao2_depth_of_field", "ao2_motion_blur", "ao2_fov",
                   "ao2_mouse_aim", "ao2_mouse_zoom_sensitivity", "ao2_aim_toggle", "ao2_walk_toggle",
                   "ao2_walk_speed", "ao2_keyboard_circle", "ao2_menu_keys"})
    out << key << " = " << GetFlagByName(key) << '\n';
  out << "ao2_aspect_ratio = " << std::quoted(GetFlagByName("ao2_aspect_ratio")) << '\n';
  out.close();
  return bool(out);
}

// The menu and the F1 window share the same live cvars and save file.
struct QuickOption {
  const char *key, *en, *ru;
  int min, max, divisor;
};
constexpr QuickOption options[] = {
    {"ao2_native_gpu_resolution_scale", "Resolution", "Разрешение", 4, 16, 4},
    {"ao2_vsync", "VSync", "VSync", 0, 1, 1},
    {"ao2_fps_overlay", "FPS counter", "Счётчик FPS", 0, 2, 1},
    {"ao2_brightness", "Brightness", "Яркость", 10, 40, 20},
    {"ao2_mouse_sensitivity", "Mouse sensitivity", "Чувствительность", 1, 100,
     10},
    {"ao2_keyboard_prompts", "Keyboard prompts", "Клавиши", 0, 1, 1},
    {"audio_mute", "Mute sound", "Без звука", 0, 1, 1}};
int hot = -1;
bool saved = false, writeError = false;
constexpr int saveRow = int(std::size(options));
bool QuickVisible() {
  return Main() && (selected == 5 || REXCVAR_GET(ao2_mp_preview_options));
}
int QuickRow(float x, float y) {
  if (!QuickVisible() || x < 640 || x >= 1140 || y < 208 ||
      y >= 208 + 40 * (saveRow + 1))
    return -1;
  return int((y - 208) / 40);
}
void Adjust(int row, int direction) {
  if (row == saveRow) {
    saved = Save();
    writeError = !saved;
    return;
  }
  saved = writeError = false;
  const auto &opt = options[row];
  if (opt.max == 1) {
    SetFlagByName(opt.key, rex::cvar::Query<bool>(opt.key) ? "false" : "true");
  } else if (row == 2) {
    ao2::perf::SetMode((ao2::perf::GetMode() + 3 + direction) % 3);
  } else {
    int value =
        int(std::lround(rex::cvar::Query<double>(opt.key) * opt.divisor));
    auto adjusted =
        double(std::clamp(value + direction, opt.min, opt.max)) / opt.divisor;
    SetFlagByName(opt.key, std::to_string(adjusted));
    if (row == 0)
      ao2::gpu::RendererSetResolutionScale(adjusted);
  }
}
void QuickPanel(const View &view) {
  auto *dl = ImGui::GetForegroundDrawList();
  auto label = [&](float x, float y, ImU32 color, const char *text) {
    dl->AddText(ImGui::GetFont(), 21 * view.scale, view.Screen(x, y), color,
                text);
  };
  dl->AddRectFilled(view.Screen(640, 158), view.Screen(1140, 528),
                    IM_COL32(19, 15, 12, 236));
  dl->AddRectFilled(view.Screen(640, 158), view.Screen(648, 202),
                    IM_COL32(176, 40, 28, 255));
  label(660, 169, ao2::ui::kEmber, L("PC SETTINGS", "НАСТРОЙКИ ПК"));
  for (int i = 0; i <= saveRow; ++i) {
    float y = 208 + 40 * i;
    if (hot == i)
      dl->AddRectFilled(view.Screen(640, y), view.Screen(1140, y + 40),
                        ao2::ui::kBloodInk);
    if (i == saveRow) {
      label(660, y + 9, ao2::ui::kEmber,
            writeError ? L("SAVE FAILED", "ОШИБКА ЗАПИСИ")
            : saved    ? L("SAVED", "СОХРАНЕНО")
                       : L("SAVE", "СОХРАНИТЬ"));
      break;
    }
    const auto &opt = options[i];
    label(660, y + 9, ao2::ui::kPaper, L(opt.en, opt.ru));
    std::string value;
    if (opt.max == 1)
      value =
          rex::cvar::Query<bool>(opt.key) ? L("On", "Вкл.") : L("Off", "Выкл.");
    else if (i == 0)
      value =
          std::to_string(int(720 * rex::cvar::Query<double>(opt.key))) + "p";
    else if (i == 2)
      value = ao2::perf::GetMode() == 2   ? L("Full", "Подр.")
              : ao2::perf::GetMode() == 1 ? "FPS"
                                          : L("Off", "Выкл.");
    else {
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%.2f",
                    rex::cvar::Query<double>(opt.key));
      value = buf;
    }
    label(950, y + 9, ao2::ui::kEmber, "<");
    label(994, y + 9, ao2::ui::kPaper, value.c_str());
    label(1100, y + 9, ao2::ui::kEmber, ">");
  }
}

bool Settings() {
  const auto size = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowBgAlpha(.98f);
  ImGui::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always,
                          {.5f, .5f});
  ImGui::SetNextWindowSize(
      {std::min(640.f, size.x * .94f), std::min(660.f, size.y * .94f)});
  ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(23, 19, 18, 249));
  ImGui::PushStyleColor(ImGuiCol_Button, ao2::ui::kBloodInk);
  ImGui::PushStyleColor(ImGuiCol_SliderGrab, ao2::ui::kEmber);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(69, 58, 50, 245));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(190, 138, 68, 240));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(155, 40, 29, 255));
  ImGui::PushStyleColor(ImGuiCol_CheckMark, ao2::ui::kEmber);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {22, 18});
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {10, 10});
  ImGui::Begin("##versus-settings", nullptr,
               ImGuiWindowFlags_NoDecoration |
                   ImGuiWindowFlags_NoSavedSettings);
  ImGui::TextColored(
      {1, .72f, .2f, 1}, "%s",
      L("VERSUS    /    PC SETTINGS", "ПРОТИВОСТОЯНИЕ    /    НАСТРОЙКИ ПК"));
  ImGui::SameLine(ImGui::GetWindowWidth() - 54);
  ImGui::TextDisabled("F1");
  ImGui::Separator();
  auto toggle = [](const char *name, const char *label) {
    bool v = rex::cvar::Query<bool>(name);
    if (ImGui::Checkbox(label, &v))
      SetFlagByName(name, v ? "true" : "false");
  };
  auto slider = [](const char *name, const char *label, float low, float high) {
    float v = float(rex::cvar::Query<double>(name));
    if (ImGui::SliderFloat(label, &v, low, high, "%.2f",
                           ImGuiSliderFlags_AlwaysClamp))
      SetFlagByName(name, std::to_string(v));
  };
  if (ImGui::BeginChild("controls", {0, -55})) {
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * .56f);
    int scale = int(ao2::gpu::RendererResolutionScale() * 4 + .5);
    if (ImGui::SliderInt(L("Render scale", "Разрешение"), &scale, 4, 16,
                         (std::to_string(scale * 180) + "p").c_str(),
                         ImGuiSliderFlags_AlwaysClamp)) {
      SetFlagByName("ao2_native_gpu_resolution_scale",
                    std::to_string(scale * .25));
      ao2::gpu::RendererSetResolutionScale(scale * .25);
    }
    constexpr const char *aspects[] = {"auto", "16:10", "16:9", "21:9"};
    const auto aspect = GetFlagByName("ao2_aspect_ratio");
    int ratio = -1;
    for (int i = 0; i < int(std::size(aspects)); ++i)
      if (aspect == aspects[i]) ratio = i;
    if (ImGui::Combo(L("Aspect (restart)", "Формат (перезапуск)"), &ratio,
                     L("Auto\00016:10\00016:9\00021:9\0", "Авто\00016:10\00016:9\00021:9\0")))
      SetFlagByName("ao2_aspect_ratio", aspects[ratio]);
    toggle("ao2_vsync", "VSync");
    toggle("ao2_fps_unlock", L("Custom FPS limit", "Свой предел FPS"));
    if (rex::cvar::Query<bool>("ao2_fps_unlock")) {
      int targetFps = rex::cvar::Query<int32_t>("ao2_fps_target");
      if (ImGui::SliderInt(L("FPS limit", "Предел FPS"), &targetFps, 20, 1000, "%d",
                           ImGuiSliderFlags_AlwaysClamp))
        SetFlagByName("ao2_fps_target", std::to_string(targetFps));
    }
    int fps = ao2::perf::GetMode();
    if (ImGui::Combo(L("F2  /  Statistics", "F2  /  Статистика"), &fps,
                     L("Off\0FPS\0Detailed\0", "Выкл.\0FPS\0Подробно\0")))
      ao2::perf::SetMode(fps);
    ImGui::SeparatorText(L("GRAPHICS", "ГРАФИКА"));
    constexpr int levels[] = {0, 2, 4, 8, 16};
    const int filter = rex::cvar::Query<int32_t>("ao2_anisotropy");
    int index = 0;
    for (int i = 1; i < int(std::size(levels)); ++i)
      if (filter == levels[i]) index = i;
    if (ImGui::Combo(L("Anisotropy", "Анизотропия"), &index,
                     L("Game\0x2\0x4\0x8\0x16\0", "Игра\0x2\0x4\0x8\0x16\0")))
      SetFlagByName("ao2_anisotropy", std::to_string(levels[index]));
    int aa = rex::cvar::Query<int32_t>("ao2_antialiasing");
    if (ImGui::Combo(L("Anti-aliasing", "Сглаживание"), &aa,
                     L("Off\0Game\0FXAA\0", "Выкл.\0Игра\0FXAA\0")))
      SetFlagByName("ao2_antialiasing", std::to_string(aa));
    int ao = rex::cvar::Query<int32_t>("ao2_ambient_occlusion");
    if (ImGui::Combo("SSAO", &ao, L("Off\0Normal\0Strong\0", "Выкл.\0Обычное\0Сильное\0")))
      SetFlagByName("ao2_ambient_occlusion", std::to_string(ao));
    if (ao) toggle("ao2_ambient_occlusion_half", L("Half resolution SSAO", "SSAO в половинном разрешении"));
    toggle("ao2_depth_of_field", L("Depth of field", "Глубина резкости"));
    slider("ao2_motion_blur", L("Motion blur", "Размытие в движении"), 0.f, 2.f);
    slider("ao2_fov", L("Field of view", "Поле зрения"), 50.f, 120.f);
    slider("ao2_brightness", L("Brightness", "Яркость"), .5f, 2.f);
    slider("ao2_contrast", L("Contrast", "Контраст"), .5f, 1.5f);
    slider("ao2_saturation", L("Saturation", "Насыщенность"), 0.f, 2.f);
    slider("ao2_sharpen", L("Sharpening", "Резкость"), 0.f, 1.f);
    ImGui::SeparatorText(L("CONTROLS", "УПРАВЛЕНИЕ"));
    bool nativeMouse = rex::cvar::Query<bool>("ao2_mouse_aim");
    if (ImGui::Checkbox(L("Native mouse aiming", "Прямое управление мышью"), &nativeMouse)) {
      SetFlagByName("ao2_mouse_aim", nativeMouse ? "true" : "false");
      SetFlagByName("mnk_mouse_to_stick", nativeMouse ? "false" : "true");
    }
    slider("ao2_mouse_sensitivity", L("Mouse sensitivity", "Чувствительность"),
           .1f, 10.f);
    slider("ao2_mouse_zoom_sensitivity", L("Zoom sensitivity", "Чувств. при прицеле"), .05f, 10.f);
    toggle("ao2_aim_toggle", L("Toggle aim", "Прицеливание по нажатию"));
    toggle("ao2_walk_toggle", L("Toggle walk", "Ходьба по нажатию"));
    slider("ao2_walk_speed", L("Walk speed", "Скорость ходьбы"), .1f, 1.f);
    toggle("ao2_keyboard_circle", L("Normalize diagonals", "Одинаковая скорость по диагонали"));
    toggle("ao2_menu_keys", L("Separate menu keys", "Отдельные клавиши меню"));
    toggle("ao2_mouse_invert_y", L("Invert mouse Y", "Инверсия мыши по Y"));
    toggle("ao2_keyboard_prompts",
           L("Keyboard prompts", "Подсказки клавиатуры"));
    toggle("audio_mute", L("Mute sound", "Без звука"));
    ImGui::PopItemWidth();
  }
  ImGui::EndChild();
  static bool failed = false;
  if (ImGui::Button(L("SAVE", "СОХРАНИТЬ"), {130, 36})) {
    failed = !Save();
    if (!failed)
      settings = false;
  }
  ImGui::SameLine();
  if (ImGui::Button(L("CLOSE", "ЗАКРЫТЬ"), {130, 36}) ||
      ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    settings = false;
  if (failed) {
    ImGui::SameLine();
    ImGui::TextUnformatted(L("Save failed", "Ошибка записи"));
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(7);
  return settings;
}

class Listener : public rex::ui::WindowInputListener {
  bool Ready() { return visible && window->HasFocus() && !ao2::menu::IsOpen(); }
  void Point(Mouse &e, bool click) {
    if (!Ready())
      return;
    std::lock_guard guard(lock);
    View view(window->GetActualPhysicalWidth(),
              window->GetActualPhysicalHeight());
    const float x = (e.x() - view.left) / view.scale;
    const float y = (e.y() - view.top) / view.scale;
    hot = QuickRow(x, y);
    if (hot >= 0) {
      Cancel();
      hovering = false;
      if (click)
        Adjust(hot, x >= 935 && x < 1030 ? -1 : 1);
      return;
    }
    hovering =
        Main() && x >= 375 && x < 600 && y >= rows[5].y && y < rows[5].y + 34;
    if (hovering) {
      Cancel();
      if (click)
        mp_ui::Toggle();
      return;
    }
    if (!click && (confirm || pending))
      return;
    if (Main() && click && y >= 580 && y <= 630) {
      Cancel();
      if (x >= 165 && x < 310)
        pending = accept;
      else if (x >= 390 && x < 630)
        pending = 0x4000;
      else if (x >= 655 && x < 930)
        pending = 0x8000;
      else if (x >= 945 && x < 1100)
        pending = back;
      deadline = Clock::now() + 300ms;
      return;
    }
    for (int i = 0; i < int(rows.size()); ++i) {
      auto &r = rows[i];
      if (x >= r.x - 25 && x <= r.x + std::max(175.f, r.vertices * 3.2f) &&
          y >= r.y + 2 && y < r.y + 35) {
        target = i;
        confirm = click;
        deadline = Clock::now() + 1800ms;
        return;
      }
    }
    Cancel();
  }
  void Press(uint16_t button) {
    std::lock_guard guard(lock);
    Cancel();
    pending = button;
    deadline = Clock::now() + 300ms;
  }
  void OnMouseMove(Mouse &e) override { Point(e, false); }
  void OnMouseDown(Mouse &e) override {
    if (!Ready())
      return;
    if (e.button() == Mouse::Button::kLeft)
      Point(e, true);
    else if (e.button() == Mouse::Button::kRight)
      Press(back);
    else
      return;
    e.set_handled(true);
  }
  void OnMouseWheel(Mouse &e) override {
    if (!Ready() || !e.scroll_y())
      return;
    {
      std::lock_guard guard(lock);
      View view(window->GetActualPhysicalWidth(),
                window->GetActualPhysicalHeight());
      hot = QuickRow((e.x() - view.left) / view.scale,
                     (e.y() - view.top) / view.scale);
      if (hot >= 0) {
        if (hot != saveRow)
          Adjust(hot, e.scroll_y() > 0 ? 1 : -1);
        e.set_handled(true);
        return;
      }
    }
    Press(e.scroll_y() > 0 ? up : down);
    e.set_handled(true);
  }
  void OnKeyDown(rex::ui::KeyEvent &e) override {
    if (Ready() && int(e.virtual_key()) == 27 && !e.prev_state()) {
      Press(back);
      e.set_handled(true);
    }
  }
} listener;
} // namespace

namespace mp_ui {
void Toggle() {
  if (settings.exchange(!settings))
    ao2::menu::CloseWindow("versus");
  else
    ao2::menu::OpenWindow("versus", Settings, true);
}
} // namespace mp_ui
namespace mp_ui {
void Attach(rex::ui::Window *w) {
  window = w;
  russian = std::string_view(ao2::lang::Code()) == "ru";
  window->AddInputListener(&listener, 40);
  if (REXCVAR_GET(ao2_mp_settings_open))
    mp_ui::Toggle();
}
bool MenuVisible() { return visible; }
void Label(float x, float y, float alpha, unsigned vertices) {
  if (frame.size() < 96 && x > -1 && x < .8f && y > -.85f && y < .9f &&
      alpha > .45f && vertices >= 6)
    frame.push_back({640 + .5f * ao2::aspect::GuestWidth() * x,
                     360 - .5f * ao2::aspect::GuestHeight() * y, alpha, vertices});
}
void EndFrame() {
  std::lock_guard guard(lock);
  rows.clear();
  std::sort(frame.begin(), frame.end(),
            [](auto &a, auto &b) { return a.x < b.x; });
  for (auto begin = frame.begin(); begin != frame.end();) {
    auto end = std::find_if(begin, frame.end(),
                            [&](auto &r) { return r.x - begin->x >= 4; });
    if (size_t(end - begin) > rows.size())
      rows.assign(begin, end);
    begin = end;
  }
  frame.clear();
  std::sort(rows.begin(), rows.end(),
            [](auto &a, auto &b) { return a.y < b.y; });
  selected = -1;
  for (int i = 0; i < int(rows.size()); ++i)
    if (rows[i].alpha > .86f) {
      if (selected >= 0) {
        selected = -1;
        break;
      }
      selected = i;
    }
  bool now = rows.size() >= 2 && rows.size() <= 20 && selected >= 0;
  if (now)
    lastMenu = Clock::now();
  // Highlight transitions briefly draw two bright rows. Keep the cursor
  // free during that animation, but wait for one selection before accepting.
  bool menu = now || Clock::now() - lastMenu < 250ms;
  if (visible.exchange(menu) != menu && menu)
    REXLOG_INFO("MP menu: {} rows, selected {}, main {}", rows.size(), selected,
                Main());
  MouseLook(!menu && !settings);
  if (!menu || target >= int(rows.size()) || Clock::now() > deadline)
    Cancel();
}
void DrawMenu() {
  std::lock_guard guard(lock);
  if (!Main() || settings)
    return;
  auto s = ImGui::GetIO().DisplaySize;
  View view(s.x, s.y);
  if (QuickVisible())
    QuickPanel(view);
  float top = rows[5].y;
  auto *dl = ImGui::GetForegroundDrawList();
  dl->AddRectFilled(view.Screen(375, top), view.Screen(600, top + 34),
                    hovering ? ao2::ui::kBloodInk : IM_COL32(20, 14, 12, 215));
  dl->AddText(ImGui::GetFont(), 20 * view.scale, view.Screen(384, top + 6),
              hovering ? ao2::ui::kPaper : ao2::ui::kEmber,
              L("F1  PC SETTINGS", "F1  НАСТРОЙКИ ПК"));
}
} // namespace mp_ui

extern "C" REX_FUNC(__imp__mp_sub_825AAC98);
extern "C" REX_FUNC(mp_sub_825AAC98) {
  const auto user = ctx.r3.u32, state = ctx.r4.u32;
  __imp__mp_sub_825AAC98(ctx, base);
  if (!user && state && !ctx.r3.u32 && visible) {
    static std::once_flag seen;
    std::call_once(seen, [&] {
      REXLOG_INFO("MP menu: player one input poll at {:08X}", uint32_t(ctx.lr));
    });
  }
  if (!user && !ctx.r3.u32 && state && window && !ao2::menu::IsOpen() &&
      rex::cvar::Query<bool>("mnk_mode")) {
    auto *p = base + state;
    ao2::shooterkeys::Apply(p);
    auto extra = ao2::actionkeys::CombinedActionButtons();
    if (!visible && window->HasFocus()) {
      p[4] |= uint8_t(extra >> 8);
      p[5] |= uint8_t(extra);
    }
  }
  if (user || ctx.r3.u32 || !state || !visible || !window ||
      !window->HasFocus() || ao2::menu::IsOpen())
    return;
  std::lock_guard guard(lock);
  const auto now = Clock::now();
  auto *pad = base + state;
  if ((pad[5] & 16) && ao2::prompts::KeyboardInputActive()) {
    pad[5] &= ~16;
    pad[4] |= 0x20;
  }
  if (now < release && held) {
    pad[4] |= uint8_t(held >> 8);
    pad[5] |= uint8_t(held);
    return;
  }
  if (now < next || now > deadline || selected < 0)
    return;
  if (pad[4] || pad[5]) {
    Cancel();
    return;
  }
  uint16_t button = pending;
  if (target >= 0 && target != selected) {
    if (lastStep == selected)
      return;
    lastStep = selected;
    button = target > selected ? down : up;
  } else {
    if (target >= 0 && confirm)
      button = accept;
    Cancel();
  }
  if (!button)
    return;
  pad[4] = uint8_t(button >> 8);
  pad[5] = uint8_t(button);
  pad[6] = pad[7] = 0;
  ++pad[3];
  held = button;
  release = now + 42ms;
  next = now + 110ms;
}
