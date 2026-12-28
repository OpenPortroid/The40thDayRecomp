// debug_menu.cpp - Recomp Settings (F1): the display, graphics, sound, controls, the
// game's settings, co-op, the testing tools and achievements.
//
// A port window (perf_host.h OpenWindow: modal, the game gets no input while
// it is open): a full screen overlay in the look of the game's own menus,
// redrawn without the game's textures (the "field kit" below, as the
// launcher's): the game darkened toward the left with ink in the corners, a
// red stamp with the section's name at the top left, the sections under it as
// the game's slanted list (a click, 1-8, Tab / Shift+Tab, Q / E), the
// section's rows in the middle (the selected one on a red plate with an
// arrow; choices as "< VALUE >", numbers on the game's tick meter), the
// selected row's help as a taped note at the right, and the hints at the
// bottom right (the gamepad's buttons only once the gamepad was used). The
// arrows pick a row and change it, Enter does it, Y puts the section's
// standard settings back. The sections:
//
// - Display: the frame rate overlay and cap, vsync, the resolution scale
//   (kept in settings\graphics.toml). Engine timing is under Debug.
// - Graphics: the picture (anisotropy, sharpening, brightness, contrast,
//   saturation) and the game's effects (anti-aliasing, AO, depth of field,
//   motion blur, FOV), kept in settings\graphics.toml.
// - Sound: the volume, mute (always or out of focus), speech, effects, music
//   (audio_settings.cpp), kept in settings\audio.toml.
// - Controls: mouse sensitivities, aiming, screen shake.
// - Game: subtitles and achievement notices.
// - Co-op: the current session and the F8 players window. The menu opens
//   on this page when an invite is pending.
// - Achievements: progress and the achievement list (achievements.h).
// - Debug: performance and engine timing, cheats, checkpoint loading,
//   network tests and UE3 console commands. Local travel and commands are
//   disabled in online co-op. A loaded checkpoint becomes the current one
//   when the game saves.
//
// The list's badges: the cheats on, an invite waiting, achievements unlocked.
// The words are English or Russian with the game's language.
//
// F1 (ao2_debug_menu_key) opens and closes it, as Esc does.
#include "debug_menu.h"

#include "achievements.h"
#include "coop.h"
#include "coop_invite.h"
#include "steam_net.h"
#include "console_cmd.h"
#include "campaign_checkpoints.h"
#include "game_language.h"
#include "guest_call.h"
#include "perf_host.h"
#include "perf_overlay.h"
#include "subtitles.h"
#include "ue3_reflect.h"
#include "ui_theme.h"
#include "settings_store.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/runtime.h>

REXCVAR_DEFINE_STRING(ao2_debug_menu_key, "F1", "Debug",
                      "Key that opens the port's menu (settings, co-op, checkpoints, cheats, console, achievements); empty = none");
REXCVAR_DEFINE_DOUBLE(ao2_game_speed, 1.0, "Cheats",
                      "Debug: game speed (WorldInfo.TimeDilation, as UE3's slomo), single player only; 1 = normal")
    .range(0.05, 8.0);

REXCVAR_DECLARE(std::string, ao2_net_mode);
REXCVAR_DECLARE(bool, ao2_god_mode);
REXCVAR_DECLARE(bool, ao2_god_partner);
REXCVAR_DECLARE(bool, ao2_infinite_ammo);
REXCVAR_DECLARE(bool, ao2_achievement_notices);
REXCVAR_DECLARE(double, ao2_achievement_sound);
REXCVAR_DECLARE(double, ao2_volume);
REXCVAR_DECLARE(bool, ao2_audio_mute);
REXCVAR_DECLARE(bool, ao2_audio_background_mute);
REXCVAR_DECLARE(double, ao2_volume_speech);
REXCVAR_DECLARE(double, ao2_volume_effects);
REXCVAR_DECLARE(double, ao2_volume_music);
REXCVAR_DECLARE(double, ao2_subtitles_scale);
REXCVAR_DECLARE(double, ao2_mouse_zoom_sensitivity);
REXCVAR_DECLARE(double, ao2_mouse_stick_sensitivity);
REXCVAR_DECLARE(bool, ao2_mouse_invert_y);
REXCVAR_DECLARE(bool, ao2_aim_toggle);
REXCVAR_DECLARE(bool, ao2_mouse_aim);
REXCVAR_DECLARE(bool, ao2_keyboard_prompts);
REXCVAR_DECLARE(bool, ao2_subtitles);
REXCVAR_DECLARE(std::string, ao2_subtitles_language);
REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DECLARE(int32_t, ao2_fps_target);
REXCVAR_DECLARE(double, ao2_native_gpu_resolution_scale);
REXCVAR_DECLARE(bool, ao2_vsync);
REXCVAR_DECLARE(int32_t, ao2_anisotropy);
REXCVAR_DECLARE(double, ao2_brightness);
REXCVAR_DECLARE(double, ao2_contrast);
REXCVAR_DECLARE(double, ao2_saturation);
REXCVAR_DECLARE(double, ao2_sharpen);
REXCVAR_DECLARE(int32_t, ao2_antialiasing);
REXCVAR_DECLARE(int32_t, ao2_ambient_occlusion);
REXCVAR_DECLARE(bool, ao2_depth_of_field);
REXCVAR_DECLARE(double, ao2_motion_blur);
REXCVAR_DECLARE(double, ao2_fov);
REXCVAR_DECLARE(std::string, ao2_aspect_ratio);
REXCVAR_DECLARE(int32_t, ao2_fps_overlay);
REXCVAR_DECLARE(bool, ao2_decouple);
REXCVAR_DECLARE(int32_t, ao2_sim_hz);
REXCVAR_DECLARE(bool, ao2_interp_camera);
REXCVAR_DECLARE(bool, ao2_interp_objects);
REXCVAR_DECLARE(bool, ao2_predict_camera);
REXCVAR_DECLARE(bool, ao2_decouple_world_time);
REXCVAR_DECLARE(bool, ao2_story_dlc);
REXCVAR_DECLARE(bool, ao2_auto_skip_cutscenes);
REXCVAR_DECLARE(double, ao2_mouse_sensitivity);
REXCVAR_DECLARE(bool, ao2_mouse_dash_smooth);
REXCVAR_DECLARE(double, ao2_camera_shake);
REXCVAR_DECLARE(std::string, ao2_coop_start_checkpoint);
REXCVAR_DECLARE(std::string, ao2_fps_overlay_key);
REXCVAR_DECLARE(std::string, ao2_players_key);
REXCVAR_DECLARE(std::string, ao2_invite_accept_key);

namespace
{
  namespace ui = ao2::ui;
  using ui::FontKind;
  using namespace ao2::guest;

  // The port's own words, in English or Russian with the game.
  const char *L(const char *english, const char *russian)
  {
    // Asked once: the language is set before the game starts.
    static const bool in_russian = ao2::lang::Russian();
    return in_russian ? russian : english;
  }

  constexpr uint32_t kWorld = 0x837BCE50; // GWorld
  constexpr uint32_t kPawnOffset = 528;   // Controller.Pawn

  // ---------------------------------------------------------------------------
  // Checkpoints
  // ---------------------------------------------------------------------------

  struct Checkpoint
  {
    std::string id;    // e.g. 05_00
    std::string title; // the game's name, "" for an in-between one
    std::string parent_title; // in-between: the name of the one it follows
  };

  struct Chapter
  {
    std::string prefix; // e.g. 05
    std::vector<Checkpoint> checkpoints;
  };

  std::filesystem::path g_data_root;

  // CheckpointName_<id>="<title>" lines of the game's English text.
  std::map<std::string, std::string> CheckpointTitles()
  {
    std::map<std::string, std::string> titles;
    std::ifstream f(g_data_root / "AO3Game" / "Localization" / "Coalesced.int", std::ios::binary);
    if (!f)
    {
      return titles;
    }
    std::stringstream buffer;
    buffer << f.rdbuf();
    std::string text = buffer.str();
    constexpr const char *kKey = "CheckpointName_";
    for (size_t at = text.find(kKey); at != std::string::npos; at = text.find(kKey, at + 1))
    {
      size_t eq = text.find("=\"", at);
      size_t end = eq == std::string::npos ? eq : text.find('"', eq + 2);
      if (end == std::string::npos || eq - at > 40 || end - eq > 80)
      {
        continue;
      }
      titles[text.substr(at + std::strlen(kKey), eq - at - std::strlen(kKey))] = text.substr(eq + 2, end - eq - 2);
    }
    return titles;
  }

  std::vector<Chapter> ScanCheckpoints()
  {
    std::map<std::string, std::string> titles = CheckpointTitles();
    std::map<std::string, Chapter> chapters;
    auto *runtime = rex::Runtime::instance();
    if (!runtime)
      return {};
    for (const auto &id : ao2::checkpoints::List(g_data_root, runtime->user_data_root()))
    {
      Checkpoint cp;
      cp.id = id;
      if (auto it = titles.find(id); it != titles.end())
      {
        cp.title = it->second;
      }
      else if (auto parent = titles.find(id.substr(0, 5)); parent != titles.end())
      {
        cp.parent_title = parent->second;
      }
      Chapter &chapter = chapters[id.substr(0, 2)];
      chapter.prefix = id.substr(0, 2);
      chapter.checkpoints.push_back(std::move(cp));
    }
    std::vector<Chapter> list;
    for (auto &[prefix, chapter] : chapters)
    {
      std::sort(chapter.checkpoints.begin(), chapter.checkpoints.end(),
                [](const Checkpoint &a, const Checkpoint &b) { return a.id < b.id; });
      list.push_back(std::move(chapter));
    }
    return list;
  }

  std::string ChapterTitle(const Chapter &chapter)
  {
    if (chapter.prefix == "00")
    {
      return L("00  ·  Tests / service", "00  ·  Тестовые / служебные");
    }
    std::string title = chapter.prefix + L("  ·  Chapter ", "  ·  Глава ") + std::to_string(std::atoi(chapter.prefix.c_str()));
    for (const Checkpoint &cp : chapter.checkpoints)
    {
      if (!cp.title.empty())
      {
        return title + "  ·  " + cp.title;
      }
    }
    return title;
  }

  // ---------------------------------------------------------------------------
  // What the game thread reads for the menu
  // ---------------------------------------------------------------------------

  struct Snapshot
  {
    bool valid = false;
    std::string level;
    bool has_pawn = false;
    float x = 0, y = 0, z = 0;
    int32_t health = 0, health_max = 0;
    float time_dilation = 1.0f;
  };

  std::mutex g_snapshot_mutex;
  Snapshot g_snapshot; // under g_snapshot_mutex
  std::atomic<bool> g_open{false}, g_close_requested{false};

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(LoadU32(base, addr));
  }

  void StoreF32(uint8_t *base, uint32_t addr, float value)
  {
    StoreU32(base, addr, std::bit_cast<uint32_t>(value));
  }

  // The local player's WorldInfo (Actor.WorldInfo of its controller), 0 if none.
  uint32_t WorldInfo(const uint8_t *base, uint32_t controller)
  {
    static int32_t offset = -2;
    if (offset == -2)
    {
      offset = ao2::ue3::PropertyOffset(base, "Actor", "WorldInfo");
    }
    uint32_t info = offset >= 0 ? LoadU32(base, controller + uint32_t(offset)) : 0;
    return ao2::ue3::IsLive(base, info) ? info : 0;
  }

  void ApplyGameSpeed(uint8_t *base, uint32_t controller)
  {
    // Whether the speed was changed (and not given back since).
    static bool applied = false;
    float speed = float(REXCVAR_GET(ao2_game_speed));
    bool wanted = std::fabs(speed - 1.0f) > 0.001f && !ao2::coop::InNetworkGame(base);
    if (!wanted && !applied)
    {
      return;
    }
    static int32_t offset = -2;
    if (offset == -2)
    {
      offset = ao2::ue3::PropertyOffset(base, "WorldInfo", "TimeDilation");
    }
    uint32_t info = controller ? WorldInfo(base, controller) : 0;
    if (!info || offset < 0)
    {
      return;
    }
    float value = wanted ? std::clamp(speed, 0.05f, 8.0f) : 1.0f;
    if (LoadF32(base, info + uint32_t(offset)) != value)
    {
      StoreF32(base, info + uint32_t(offset), value);
    }
    applied = wanted;
  }

  void TakeSnapshot(const uint8_t *base, uint32_t controller)
  {
    Snapshot snap;
    snap.valid = true;
    uint32_t world = LoadU32(base, kWorld);
    if (ao2::ue3::IsLive(base, world))
    {
      snap.level = ao2::ue3::ObjectName(base, LoadU32(base, world + 40));
    }
    uint32_t pawn = controller ? LoadU32(base, controller + kPawnOffset) : 0;
    static int32_t location = -2, health = -2, health_max = -2, dilation = -2;
    if (location == -2)
    {
      location = ao2::ue3::PropertyOffset(base, "Actor", "Location");
      health = ao2::ue3::PropertyOffset(base, "Pawn", "Health");
      health_max = ao2::ue3::PropertyOffset(base, "Pawn", "HealthMax");
      dilation = ao2::ue3::PropertyOffset(base, "WorldInfo", "TimeDilation");
    }
    if (pawn && ao2::ue3::IsLive(base, pawn))
    {
      snap.has_pawn = true;
      if (location >= 0)
      {
        snap.x = LoadF32(base, pawn + uint32_t(location));
        snap.y = LoadF32(base, pawn + uint32_t(location) + 4);
        snap.z = LoadF32(base, pawn + uint32_t(location) + 8);
      }
      snap.health = health >= 0 ? int32_t(LoadU32(base, pawn + uint32_t(health))) : 0;
      snap.health_max = health_max >= 0 ? int32_t(LoadU32(base, pawn + uint32_t(health_max))) : 0;
    }
    uint32_t info = controller ? WorldInfo(base, controller) : 0;
    if (info && dilation >= 0)
    {
      snap.time_dilation = LoadF32(base, info + uint32_t(dilation));
    }
    std::lock_guard lock(g_snapshot_mutex);
    g_snapshot = std::move(snap);
  }

  // ---------------------------------------------------------------------------
  // Drawing
  // ---------------------------------------------------------------------------

  const uint8_t *GuestBase()
  {
    auto *runtime = rex::Runtime::instance();
    return runtime ? runtime->virtual_membase() : nullptr;
  }

  // A hover state kept by ImGui for `id` (0..1, eased).
  float Eased(const char *id, bool on, float speed = 14.0f)
  {
    float &h = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(id), 0.0f);
    h = ui::Approach(h, on ? 1.0f : 0.0f, speed);
    return h;
  }

  bool Hovering(ImVec2 mn, ImVec2 mx, bool live)
  {
    return live && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(mn, mx);
  }

  // `text` wrapped to `width` at `pos`; returns the y under it.
  float Wrapped(ImDrawList *dl, FontKind kind, ImVec2 pos, float width, ImU32 col, const char *text)
  {
    ImFont *font = ui::Font(kind);
    float size = ui::FontSize(kind);
    dl->AddText(font, size, ImVec2(std::floor(pos.x), std::floor(pos.y)), col, text, nullptr, width);
    return pos.y + font->CalcTextSizeA(size, FLT_MAX, width, text).y;
  }

  // --- The field kit: the game's own menus redrawn, no textures of the game ---------------------------------------
  // Slanted plates at 14 degrees, the blood red highlight with a white arrow or dot, a rough red stamp for the
  // title, the options meter's thin ticks, a taped paper note for the help, ink splatter in the corners. The
  // launcher draws the same (launcher\src\Style.cs).

  constexpr float kSlant = 0.25f; // tan(14 degrees)
  constexpr float kPi = 3.14159265f;

  // A small deterministic random sequence (the splatter and the stamp's rough edges stay put from frame to frame).
  struct Rng
  {
    uint32_t state;
    float operator()()
    {
      state = state * 1664525u + 1013904223u;
      return float(state >> 8) / 16777216.0f;
    }
  };

  uint32_t Hash(const char *text)
  {
    uint32_t h = 2166136261u;
    for (; *text; ++text)
    {
      h = (h ^ uint8_t(*text)) * 16777619u;
    }
    return h;
  }

  // Capitals of `text`: Latin and Cyrillic.
  std::string Upper(const char *text)
  {
    std::string out;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p)
    {
      unsigned char c = *p;
      if (c >= 'a' && c <= 'z')
      {
        out += char(c - 32);
      }
      else if (c == 0xD0 && p[1] >= 0xB0 && p[1] <= 0xBF) // а-п
      {
        out += char(0xD0);
        out += char(p[1] - 0x20);
        ++p;
      }
      else if (c == 0xD1 && p[1] >= 0x80 && p[1] <= 0x8F) // р-я
      {
        out += char(0xD0);
        out += char(p[1] + 0x20);
        ++p;
      }
      else if (c == 0xD1 && p[1] == 0x91) // ё
      {
        out += char(0xD0);
        out += char(0x81);
        ++p;
      }
      else
      {
        out += char(c);
      }
    }
    return out;
  }

  // A plate slanted as the game's (its top edge further right), coloured `left` to `right`.
  void SkewQuad(ImDrawList *dl, ImVec2 mn, ImVec2 mx, ImU32 left, ImU32 right)
  {
    float k = (mx.y - mn.y) * kSlant * 0.5f;
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    dl->PrimReserve(6, 4);
    ImDrawIdx i = ImDrawIdx(dl->_VtxCurrentIdx);
    dl->PrimWriteIdx(i);
    dl->PrimWriteIdx(ImDrawIdx(i + 1));
    dl->PrimWriteIdx(ImDrawIdx(i + 2));
    dl->PrimWriteIdx(i);
    dl->PrimWriteIdx(ImDrawIdx(i + 2));
    dl->PrimWriteIdx(ImDrawIdx(i + 3));
    dl->PrimWriteVtx(ImVec2(mn.x + k, mn.y), uv, left);
    dl->PrimWriteVtx(ImVec2(mx.x + k, mn.y), uv, right);
    dl->PrimWriteVtx(ImVec2(mx.x - k, mx.y), uv, right);
    dl->PrimWriteVtx(ImVec2(mn.x - k, mx.y), uv, left);
  }

  // Turns what was drawn since vertex `from` by `angle` (radians) about `c`, scaled by `scale`.
  void Turn(ImDrawList *dl, int from, float angle, ImVec2 c, float scale = 1.0f)
  {
    float cs = std::cos(angle) * scale, sn = std::sin(angle) * scale;
    for (int i = from; i < dl->VtxBuffer.Size; ++i)
    {
      ImVec2 &p = dl->VtxBuffer[i].pos;
      float x = p.x - c.x, y = p.y - c.y;
      p = ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs);
    }
  }

  // A rectangle with torn edges (clockwise, as ImGui's filling wants).
  void RoughRect(ImDrawList *dl, ImVec2 mn, ImVec2 mx, ImU32 col, uint32_t seed, float amp)
  {
    Rng r{seed};
    ImVec2 pts[64];
    int n = 0;
    auto edge = [&](ImVec2 a, ImVec2 b, int steps) {
      for (int i = 0; i < steps; ++i)
      {
        float t = float(i) / float(steps);
        pts[n++] = ImVec2(a.x + (b.x - a.x) * t + (r() - 0.5f) * 2.0f * amp,
                          a.y + (b.y - a.y) * t + (r() - 0.5f) * 2.0f * amp);
      }
    };
    edge(mn, ImVec2(mx.x, mn.y), 22);
    edge(ImVec2(mx.x, mn.y), mx, 8);
    edge(mx, ImVec2(mn.x, mx.y), 22);
    edge(ImVec2(mn.x, mx.y), mn, 8);
    dl->AddConcavePolyFilled(pts, n, col);
  }

  // The red stamp at `pos`: `text` in Impact, dark on a worn red label, turned by `degrees`; `pop` (0..1) swells it
  // as it lands. Its height.
  void Stamp(ImDrawList *dl, ImVec2 pos, float width, const char *text, float degrees, float a)
  {
    float s = ui::Scale();
    ImFont *font = ui::Font(FontKind::kStamp);
    float size = ui::FontSize(FontKind::kStamp);
    float padx = 16.0f * s, pad_top = 4.0f * s, pad_bottom = 6.0f * s;
    size *= std::min(1.0f, (width - 2.0f * padx) / ui::TextSize(FontKind::kStamp, text).x);
    ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    ImVec2 mn = pos, mx(pos.x + ts.x + 2.0f * padx, pos.y + ts.y + pad_top + pad_bottom);
    int from = dl->VtxBuffer.Size;
    uint32_t seed = Hash(text);
    RoughRect(dl, ImVec2(mn.x + 5.0f * s, mn.y + 6.0f * s), ImVec2(mx.x + 5.0f * s, mx.y + 6.0f * s),
              ui::Fade(ui::kInk, 0.55f * a), seed + 7, 1.6f * s);
    RoughRect(dl, mn, mx, ui::Fade(ui::kBlood, a), seed, 1.6f * s);
    dl->AddText(font, size, ImVec2(mn.x + padx, mn.y + pad_top), ui::Fade(ui::kBloodInk, a), text);
    // Worn: specks of the red over the ink and of the ink over the red.
    Rng r{seed ^ 0x9E3779B9u};
    for (int i = 0; i < 70; ++i)
    {
      ImVec2 p(mn.x + r() * (mx.x - mn.x), mn.y + r() * (mx.y - mn.y));
      bool dark = r() < 0.5f;
      dl->AddCircleFilled(p, (0.6f + r() * 1.3f) * s,
                          ui::Fade(dark ? ui::kBloodInk : ui::kBlood, (dark ? 0.35f : 0.8f) * a), 6);
    }
    Turn(dl, from, degrees * kPi / 180.0f, ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f));
  }

  // Ink splatter in the corners of [p0, p0 + size].
  void InkSplatter(ImDrawList *dl, ImVec2 p0, ImVec2 size, float a, uint32_t seed)
  {
    Rng r{seed};
    float w = size.x, h = size.y;
    struct Spot
    {
      float x, y, size;
    };
    const Spot spots[] = {{0.0f, 0.0f, 0.24f}, {0.0f, h, 0.2f}, {w, h, 0.18f}, {w * 0.31f, 0.0f, 0.08f}};
    auto blob = [&](float x, float y, float radius, float alpha) {
      ImVec2 pts[12];
      for (int k = 0; k < 12; ++k)
      {
        float t = float(k) / 12.0f * 2.0f * kPi, rr = radius * (0.7f + r() * 0.5f);
        pts[k] = ImVec2(p0.x + x + std::cos(t) * rr, p0.y + y + std::sin(t) * rr);
      }
      dl->AddConcavePolyFilled(pts, 12, ui::Fade(IM_COL32(0, 0, 0, 255), alpha * a));
    };
    for (const Spot &spot : spots)
    {
      for (int i = 0; i < 14; ++i)
      {
        float ang = r() * 2.0f * kPi, d = r() * w * spot.size * 0.5f;
        blob(spot.x + std::cos(ang) * d, spot.y + std::sin(ang) * d * 0.7f, w * spot.size * (0.08f + r() * 0.16f),
             0.55f + r() * 0.4f);
      }
      for (int i = 0; i < 36; ++i)
      {
        float ang = r() * 2.0f * kPi, d = w * spot.size * (0.35f + r() * 0.7f);
        blob(spot.x + std::cos(ang) * d, spot.y + std::sin(ang) * d * 0.7f, 1.0f + r() * w * 0.004f,
             0.5f + r() * 0.5f);
      }
    }
  }

  // The game's options meter over [mn, mx]: thin upright ticks; a dim copy is the track, the bright copy is cut
  // at `t` (so it fills smoothly, not by whole ticks), a taller cap marks the value.
  void Meter(ImDrawList *dl, ImVec2 mn, ImVec2 mx, float t, ImU32 on, ImU32 off, ImU32 cap)
  {
    float s = ui::Scale(), tick = 3.0f * s, pitch = 9.0f * s;
    float cut = mn.x + (mx.x - mn.x) * ui::Clamp01(t);
    for (float x = mn.x; x + tick <= mx.x + 0.5f; x += pitch)
    {
      if (x + tick <= cut)
      {
        dl->AddRectFilled(ImVec2(x, mn.y), ImVec2(x + tick, mx.y), on);
      }
      else if (x < cut)
      {
        dl->AddRectFilled(ImVec2(x, mn.y), ImVec2(cut, mx.y), on);
        dl->AddRectFilled(ImVec2(cut, mn.y), ImVec2(x + tick, mx.y), off);
      }
      else
      {
        dl->AddRectFilled(ImVec2(x, mn.y), ImVec2(x + tick, mx.y), off);
      }
    }
    dl->AddRectFilled(ImVec2(cut - 5.0f * s, mn.y - 7.0f * s), ImVec2(cut + 5.0f * s, mx.y + 7.0f * s),
                      ui::Fade(cap, 0.18f));
    dl->AddRectFilled(ImVec2(cut - 3.0f * s, mn.y - 5.0f * s), ImVec2(cut + 3.0f * s, mx.y + 5.0f * s), cap);
  }

  // A filled triangle pointing left (dir < 0) or right around `c`.
  void Tri(ImDrawList *dl, ImVec2 c, float dir, float size, ImU32 col)
  {
    float hw = size * 0.5f, hh = size * 0.6f;
    if (dir < 0.0f)
    {
      dl->AddTriangleFilled(ImVec2(c.x - hw, c.y), ImVec2(c.x + hw, c.y - hh), ImVec2(c.x + hw, c.y + hh), col);
    }
    else
    {
      dl->AddTriangleFilled(ImVec2(c.x - hw, c.y - hh), ImVec2(c.x + hw, c.y), ImVec2(c.x - hw, c.y + hh), col);
    }
  }

  // The selected row's arrow: a ">" around `c`.
  void Chevron(ImDrawList *dl, ImVec2 c, float size, ImU32 col, float thickness)
  {
    ImVec2 pts[3] = {ImVec2(c.x - size * 0.5f, c.y - size), ImVec2(c.x + size * 0.5f, c.y),
                     ImVec2(c.x - size * 0.5f, c.y + size)};
    dl->AddPolyline(pts, 3, col, ImDrawFlags_None, thickness);
  }

  // A gamepad's face button ("A", "B", "X", "Y") as a coloured ball, or a bumper ("LB", "RB") as a grey cap, at
  // `x` (left) around `cy`; its width.
  float PadGlyph(ImDrawList *dl, float x, float cy, const char *name, float a)
  {
    float s = ui::Scale(), r = 13.0f * s;
    bool bumper = name[1] != 0;
    ImVec2 ts = ui::TextSize(FontKind::kDisplaySmall, name);
    if (bumper)
    {
      float w = std::max(46.0f * s, ts.x + 18.0f * s);
      ImVec2 mn(x, cy - r), mx(x + w, cy + r);
      dl->AddRectFilled(ImVec2(mn.x - 1.5f * s, mn.y - 1.5f * s), ImVec2(mx.x + 1.5f * s, mx.y + 1.5f * s),
                        ui::Fade(IM_COL32(0, 0, 0, 255), a), 7.0f * s);
      dl->AddRectFilledMultiColor(mn, mx, ui::Fade(IM_COL32(242, 242, 242, 255), a),
                                  ui::Fade(IM_COL32(242, 242, 242, 255), a), ui::Fade(IM_COL32(185, 185, 185, 255), a),
                                  ui::Fade(IM_COL32(185, 185, 185, 255), a));
      ui::Text(dl, FontKind::kDisplaySmall, ImVec2(x + (w - ts.x) * 0.5f, cy - ts.y * 0.5f),
               ui::Fade(IM_COL32(34, 34, 34, 255), a), name);
      return w;
    }
    ImU32 dark, light;
    switch (name[0])
    {
    case 'A':
      dark = IM_COL32(47, 138, 29, 255), light = IM_COL32(143, 227, 106, 255);
      break;
    case 'B':
      dark = IM_COL32(167, 18, 12, 255), light = IM_COL32(255, 107, 94, 255);
      break;
    case 'X':
      dark = IM_COL32(18, 70, 167, 255), light = IM_COL32(110, 160, 255, 255);
      break;
    default:
      dark = IM_COL32(196, 138, 0, 255), light = IM_COL32(255, 226, 122, 255);
      break;
    }
    ImVec2 c(x + r, cy);
    dl->AddCircleFilled(c, r + 1.5f * s, ui::Fade(IM_COL32(0, 0, 0, 255), a), 24);
    dl->AddCircleFilled(c, r, ui::Fade(dark, a), 24);
    dl->AddCircleFilled(ImVec2(c.x - r * 0.15f, c.y - r * 0.2f), r * 0.68f, ui::Fade(light, 0.75f * a), 24);
    ui::Text(dl, FontKind::kDisplaySmall, ImVec2(c.x - ts.x * 0.5f, cy - ts.y * 0.5f + 1.0f * s),
             ui::Fade(IM_COL32(0, 0, 0, 160), a), name);
    ui::Text(dl, FontKind::kDisplaySmall, ImVec2(c.x - ts.x * 0.5f, cy - ts.y * 0.5f), ui::Fade(ui::kWhite, a), name);
    return 2.0f * r;
  }

  // A keyboard key's name in a thin frame at `x` around `cy`; its width.
  float KeyFrame(ImDrawList *dl, float x, float cy, const char *key, float a)
  {
    float s = ui::Scale();
    ImVec2 ts = ui::SpacedSize(FontKind::kDisplaySmall, key, 0.05f);
    float w = ts.x + 14.0f * s, h = ts.y + 4.0f * s;
    dl->AddRect(ImVec2(x, cy - h * 0.5f), ImVec2(x + w, cy + h * 0.5f), ui::Fade(ui::kPaper, 0.35f * a), 4.0f * s,
                ImDrawFlags_None, 1.0f * s);
    ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(x + 7.0f * s, cy - ts.y * 0.5f), ui::Fade(ui::kDust, a), key, 0.05f);
    return w;
  }

  // The taped field note at `pos`, `w` wide: the title in capitals, the text, a dashed rule and `meta`; turned a
  // little. Its height.
  float FieldNote(ImDrawList *dl, ImVec2 pos, float w, const char *title, const char *body, const char *meta, float a)
  {
    float s = ui::Scale(), pad = 30.0f * s, wrap = w - 2.0f * pad;
    std::string head = Upper(title ? title : "");
    ImFont *tf = ui::Font(FontKind::kDisplay);
    float tsz = ui::FontSize(FontKind::kDisplay) * 1.15f;
    float th = tf->CalcTextSizeA(tsz, FLT_MAX, wrap, head.c_str()).y;
    ImFont *bf = ui::Font(FontKind::kNote);
    float bsz = ui::FontSize(FontKind::kNote);
    float bh = body && *body ? bf->CalcTextSizeA(bsz, FLT_MAX, wrap, body).y : 0.0f;
    float mh = meta && *meta ? ui::FontSize(FontKind::kDisplaySmall) + 26.0f * s : 0.0f;
    float h = pad * 0.95f + th + (bh > 0.0f ? 12.0f * s + bh : 0.0f) + mh + pad * 0.85f;
    ImVec2 mn = pos, mx(pos.x + w, pos.y + h);

    int from = dl->VtxBuffer.Size;
    for (int k = 3; k >= 1; --k)
    {
      float o = float(k) * 4.0f * s;
      dl->AddRectFilled(ImVec2(mn.x + o, mn.y + o * 1.4f), ImVec2(mx.x + o, mx.y + o * 1.4f),
                        ui::Fade(IM_COL32(0, 0, 0, 255), 0.22f * a), 6.0f * s);
    }
    RoughRect(dl, mn, mx, ui::Fade(ui::kNotePaper, a), Hash(head.c_str()) | 1u, 1.1f * s);
    {
      int tape = dl->VtxBuffer.Size;
      ImVec2 tmn(mn.x + w * 0.33f, mn.y - 17.0f * s), tmx(tmn.x + 116.0f * s, tmn.y + 34.0f * s);
      dl->AddRectFilled(tmn, tmx, ui::Fade(ui::kPaper, 0.42f * a));
      Turn(dl, tape, -5.0f * kPi / 180.0f, ImVec2((tmn.x + tmx.x) * 0.5f, (tmn.y + tmx.y) * 0.5f));
    }
    float y = mn.y + pad * 0.95f;
    dl->AddText(tf, tsz, ImVec2(std::floor(mn.x + pad), std::floor(y)), ui::Fade(ui::kNoteInk, a), head.c_str(),
                nullptr, wrap);
    y += th;
    if (bh > 0.0f)
    {
      y += 12.0f * s;
      dl->AddText(bf, bsz, ImVec2(std::floor(mn.x + pad), std::floor(y)), ui::Fade(ui::kNoteInk, a), body, nullptr,
                  wrap);
      y += bh;
    }
    if (mh > 0.0f)
    {
      y += 14.0f * s;
      for (float x = mn.x + pad; x < mx.x - pad; x += 9.0f * s)
      {
        dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + 5.0f * s, mx.x - pad), y), ui::Fade(ui::kNoteInk, 0.4f * a),
                    1.0f * s);
      }
      y += 10.0f * s;
      ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(mn.x + pad, y), ui::Fade(ui::kNoteDim, a), meta, 0.06f);
    }
    Turn(dl, from, 0.6f * kPi / 180.0f, ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f));
    return h;
  }

  // The sections, in the list's order (keys 1-8, Tab, Q / E).
  enum Tab
  {
    kTabDisplay,
    kTabGraphics,
    kTabSound,
    kTabControls,
    kTabGame,
    kTabOnline,
    kTabAchievements,
    kTabDebug,
    kTabCount,
  };

  enum DebugPage
  {
    kDebugDiagnostics,
    kDebugCheats,
    kDebugCheckpoints,
    kDebugNetwork,
    kDebugConsole,
    kDebugPageCount,
  };

  constexpr bool RowsPage(int tab, int debug_page)
  {
    return tab <= kTabGame || (tab == kTabDebug && (debug_page == kDebugDiagnostics || debug_page == kDebugCheats));
  }

  struct TabName
  {
    const char *english, *russian;
  };
  constexpr TabName kTabNames[kTabCount] = {
      {"DISPLAY", "ЭКРАН"}, {"GRAPHICS", "ГРАФИКА"}, {"AUDIO", "ЗВУК"},
      {"CONTROLS", "УПРАВЛЕНИЕ"}, {"GAMEPLAY", "ИГРОВОЙ ПРОЦЕСС"},
      {"CO-OP", "КООПЕРАТИВ"}, {"ACHIEVEMENTS", "ДОСТИЖЕНИЯ"},
      {"DEBUG", "ДЕБАГ"},
  };

  constexpr TabName kDebugNames[kDebugPageCount] = {
      {"DIAGNOSTICS", "ДИАГНОСТИКА"}, {"CHEATS", "ЧИТЫ"}, {"CHECKPOINTS", "ЧЕКПОИНТЫ"},
      {"NETWORK", "СЕТЬ"}, {"CONSOLE", "КОНСОЛЬ"},
  };

  const char *NavigationGroup(int tab)
  {
    switch (tab)
    {
    case kTabDisplay: return L("SETTINGS", "НАСТРОЙКИ");
    case kTabOnline: return L("ONLINE & PROGRESS", "СЕТЬ И ПРОГРЕСС");
    case kTabDebug: return L("TOOLS", "ИНСТРУМЕНТЫ");
    default: return nullptr;
    }
  }

  constexpr ImU32 kBadgeGold = IM_COL32(236, 192, 96, 255);

  int g_theme_colors = 0;

  // The theme's colours on ImGui's own widgets (the lists, the console; popped by PopTheme).
  void PushTheme(float alpha)
  {
    float s = ui::Scale();
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 8.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 12.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f * s, 7.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * s, 8.0f * s));
    const std::pair<ImGuiCol, ImU32> colors[] = {
        {ImGuiCol_ChildBg, ui::Fade(ui::kInk, 0.45f)},
        {ImGuiCol_PopupBg, ui::kPanel},
        {ImGuiCol_Border, ui::Fade(ui::kPaper, 0.14f)},
        {ImGuiCol_Text, ui::kPaper},
        {ImGuiCol_TextDisabled, ui::kDust},
        {ImGuiCol_FrameBg, ui::Fade(ui::kInk, 0.7f)},
        {ImGuiCol_FrameBgHovered, ui::Fade(ui::kBlood, 0.25f)},
        {ImGuiCol_FrameBgActive, ui::Fade(ui::kBlood, 0.40f)},
        {ImGuiCol_Button, ui::Fade(ui::kBlood, 0.8f)},
        {ImGuiCol_ButtonHovered, ui::kBlood},
        {ImGuiCol_ButtonActive, IM_COL32(170, 10, 10, 255)},
        {ImGuiCol_Header, ui::Fade(ui::kBlood, 0.35f)},
        {ImGuiCol_HeaderHovered, ui::Fade(ui::kBlood, 0.6f)},
        {ImGuiCol_HeaderActive, ui::Fade(ui::kBlood, 0.85f)},
        {ImGuiCol_CheckMark, ui::kWhite},
        {ImGuiCol_SliderGrab, ui::kBlood},
        {ImGuiCol_SliderGrabActive, ui::kWhite},
        {ImGuiCol_Separator, ui::Fade(ui::kPaper, 0.14f)},
        {ImGuiCol_ScrollbarBg, ui::Fade(ui::kWhite, 0.0f)},
        {ImGuiCol_ScrollbarGrab, ui::Fade(ui::kBlood, 0.6f)},
        {ImGuiCol_ScrollbarGrabHovered, ui::Fade(ui::kBlood, 0.8f)},
        {ImGuiCol_ScrollbarGrabActive, ui::kBlood},
        {ImGuiCol_TextSelectedBg, ui::Fade(ui::kBlood, 0.45f)},
    };
    for (const auto &[col, value] : colors)
    {
      ImGui::PushStyleColor(col, value);
    }
    g_theme_colors = IM_ARRAYSIZE(colors);
    ImGui::PushFont(ui::Font(FontKind::kBody), ui::FontSize(FontKind::kBody));
  }

  void PopTheme()
  {
    ImGui::PopFont();
    ImGui::PopStyleColor(g_theme_colors);
    ImGui::PopStyleVar(10);
  }

  // A group caption inside ImGui's flow (the lists' pages), as the rows' groups.
  void FlowSection(const char *label)
  {
    float s = ui::Scale();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImVec2 size = ui::SpacedSize(FontKind::kDisplaySmall, label, 0.3f);
    float right = pos.x + ImGui::GetContentRegionAvail().x;
    ui::Spaced(dl, FontKind::kDisplaySmall, pos, ui::kEmber, label, 0.3f);
    float ly = std::floor(pos.y + size.y * 0.55f);
    ImU32 from = ui::Fade(ui::kEmber, 0.4f), to = ui::Fade(ui::kEmber, 0.0f);
    dl->AddRectFilledMultiColor(ImVec2(pos.x + size.x + 16.0f * s, ly), ImVec2(right, ly + 1.0f * s), from, to, to,
                                from);
    ImGui::Dummy(ImVec2(0.0f, size.y + 2.0f * s));
  }

  void Hint(const char *text)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::kMuted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
  }

// A row for a bool cvar (Off / On) and one for a number's slider; inside Menu, between BeginRows and EndRows.
#define AO2_TOGGLE_ROW(cvar, label, help, enabled)                                                                     \
  do                                                                                                                   \
  {                                                                                                                    \
    bool value_ = REXCVAR_GET(cvar);                                                                                   \
    if (ToggleRow(#cvar, label, help, value_, &value_, enabled))                                                       \
    {                                                                                                                  \
      REXCVAR_SET(cvar, value_);                                                                                       \
    }                                                                                                                  \
  } while (0)
#define AO2_SLIDER_ROW(cvar, label, help, lo, hi, format, step, shown, enabled)                                        \
  do                                                                                                                   \
  {                                                                                                                    \
    using Value_ = std::decay_t<decltype(REXCVAR_GET(cvar))>;                                                          \
    double value_ = double(REXCVAR_GET(cvar));                                                                         \
    char text_[32];                                                                                                    \
    std::snprintf(text_, sizeof(text_), format, value_ * (shown));                                                     \
    if (SliderRow(#cvar, label, help, value_, lo, hi, text_, shown, step, enabled))                                                 \
    {                                                                                                                  \
      REXCVAR_SET(cvar, Value_(std::is_integral_v<Value_> ? std::round(value_) : value_));                                                 \
    }                                                                                                                  \
  } while (0)

  // The menu: a full screen overlay in the game's own menus' look (the field kit above): a red stamp with the
  // section's name at the top left, the sections under it, the section's rows in the middle, the selected row's
  // help as a taped note at the right, the buttons' hints at the bottom right (the gamepad's only after the gamepad
  // was used). The content slides in from the side it was picked on. Esc, F1 and Back play it out.
  struct Menu
  {
    static constexpr float kOpenTime = 0.3f;
    static constexpr float kCloseTime = 0.18f;

    std::vector<Chapter> chapters;
    bool scanned = false;
    std::string selected;
    char filter[32] = {};
    std::vector<std::string> recent; // newest first
    char command[256] = {};
    int history_seen = 0;
    bool console_focus = false;
    char coop_checkpoint[16] = {};
    double opened = -1.0;
    double closing = -1.0;

    int tab = kTabDisplay; // kept between openings
    int debug_page = kDebugDiagnostics;
    int tab_dir = 1;
    double tab_changed = 0.0;
    bool fresh = true; // the section's first frame: its content starts over
    float content_alpha = 1.0f;
    double badges_time = 0.0;
    int ach_got = 0, ach_total = 0;

    // The rows: the selected one (the mouse over a row or the arrows pick it), the count drawn this frame and the
    // last, what the keys asked of the selected row this frame.
    int sel = 0;
    int rows_seen = 0, rows_last = 0;
    int step = 0;          // Left / Right: -1, +1
    bool activate = false; // Enter / A
    bool keys_moved = false; // the arrows moved the selection: scrolled into view
    bool reset_now = false;  // Y: the section's settings back to the standard ones
    bool can_reset = false;  // the section drawn has standard settings to go back to
    bool pad_input = false;  // the gamepad was used last: its buttons in the hints
    // The selected row's note.
    const char *note_title = nullptr, *note_body = nullptr, *note_meta = nullptr;
    const char *group_meta = nullptr; // what the current group's rows say of saving

    // The rows being drawn (BeginRows .. EndRows).
    float rx0 = 0.0f, rx1 = 0.0f, ry = 0.0f, ry_top = 0.0f, ra = 1.0f;
    bool rlive = true;

    void Load(const std::string &id)
    {
      ao2::console::Queue("checkpoint " + id);
      std::erase(recent, id);
      recent.insert(recent.begin(), id);
      if (recent.size() > 6)
      {
        recent.resize(6);
      }
    }

    const Checkpoint *Find(const std::string &id) const
    {
      for (const Chapter &chapter : chapters)
      {
        for (const Checkpoint &cp : chapter.checkpoints)
        {
          if (cp.id == id)
          {
            return &cp;
          }
        }
      }
      return nullptr;
    }

    std::string Label(const Checkpoint &cp) const
    {
      if (!cp.title.empty())
      {
        return cp.id + "    " + cp.title;
      }
      if (!cp.parent_title.empty())
      {
        return cp.id + "    " + cp.parent_title + L("  (in-between)", "  (промежуточный)");
      }
      return cp.id;
    }

    bool Matches(const Checkpoint &cp, const std::string &needle) const
    {
      if (needle.empty())
      {
        return true;
      }
      std::string hay = cp.id + " " + cp.title + " " + cp.parent_title;
      std::transform(hay.begin(), hay.end(), hay.begin(), [](char c) { return char(std::tolower(uint8_t(c))); });
      return hay.find(needle) != std::string::npos;
    }

    void BeginClose()
    {
      if (closing < 0.0)
      {
        closing = ImGui::GetTime();
      }
    }

    void SetTab(int to, double now)
    {
      to = (to + kTabCount) % kTabCount;
      if (to == tab)
      {
        return;
      }
      tab_dir = to > tab ? 1 : -1;
      tab = to;
      tab_changed = now;
      fresh = true;
      sel = 0;
      rows_last = 0;
    }

    void SetDebugPage(int page)
    {
      debug_page = (page + kDebugPageCount) % kDebugPageCount;
      sel = 0;
      rows_last = 0;
    }

    float DebugTabs(ImVec2 pos, float width, float a, bool live)
    {
      const float s = ui::Scale(), gap = 7.0f * s, h = 40.0f * s;
      const int columns = width >= 740.0f * s ? int(kDebugPageCount) : 3;
      const float w = (width - (columns - 1) * gap) / columns;
      for (int i = 0; i < kDebugPageCount; ++i)
      {
        const ImVec2 at(pos.x + (i % columns) * (w + gap), pos.y + (i / columns) * (h + gap));
        ImGui::PushID(i);
        if (ui::Button("debug_page", at, ImVec2(w, h), L(kDebugNames[i].english, kDebugNames[i].russian),
                       i == debug_page ? ui::ButtonStyle::kPrimary : ui::ButtonStyle::kOutline, live, a))
        {
          SetDebugPage(i);
        }
        if (ImGui::IsItemHovered())
        {
          ImGui::SetTooltip("%s", L("[ / ] or LT / RT to switch debug pages.", "[ / ] или LT / RT переключают страницы дебага."));
        }
        ImGui::PopID();
      }
      return pos.y + ((kDebugPageCount + columns - 1) / columns) * (h + gap) + 9.0f * s;
    }

    // Y on a page with standard settings: true once, for the page to put them back.
    bool TakeReset()
    {
      can_reset = true;
      bool r = reset_now;
      reset_now = false;
      return r;
    }

    // --- The settings sections' rows -------------------------------------------

    static float RowHeight()
    {
      return 54.0f * ui::Scale();
    }
    // The value column at the right of the rows.
    float ValueWidth() const
    {
      return std::min(300.0f * ui::Scale(), (rx1 - rx0) * 0.44f);
    }

    // A group's caption in ember capitals with a fading line; `meta`: what its rows say of saving (the note's foot).
    void BeginRows(const char *label, const char *meta = nullptr)
    {
      float s = ui::Scale();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      if (ry > ry_top + 1.0f)
      {
        ry += 20.0f * s;
      }
      ImVec2 ts = ui::SpacedSize(FontKind::kDisplaySmall, label, 0.3f);
      ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(rx0 + 6.0f * s, ry), ui::Fade(ui::kEmber, ra), label, 0.3f);
      float ly = std::floor(ry + ts.y * 0.55f), lx = rx0 + 6.0f * s + ts.x + 16.0f * s;
      if (lx < rx1)
      {
        ImU32 from = ui::Fade(ui::kEmber, 0.4f * ra), to = ui::Fade(ui::kEmber, 0.0f);
        dl->AddRectFilledMultiColor(ImVec2(lx, ly), ImVec2(rx1, ly + 1.0f * s), from, to, to, from);
      }
      ry += ts.y + 8.0f * s;
      group_meta = meta;
    }

    void EndRows()
    {
      ry += 2.0f * ui::Scale();
    }

    struct RowState
    {
      bool on;     // the selected row
      float h;     // its highlight, eased
      ImVec2 mn, mx;
    };

    // A row: the mouse over it selects it; the selected one has the red plate and the arrow, and its help goes to
    // the note. Draws the label (dim when `enabled` is false).
    RowState RowBase(const char *id, const char *label, const char *help, bool enabled = true)
    {
      float s = ui::Scale(), row_h = RowHeight();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      ImGuiIO &io = ImGui::GetIO();
      int index = rows_seen++;
      ImVec2 mn(rx0, ry), mx(rx1, ry + row_h);
      if (Hovering(mn, mx, rlive) &&
          (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
      {
        sel = index;
      }
      bool on = index == sel;
      if (on)
      {
        note_title = label;
        note_body = help;
        note_meta = group_meta;
        if (keys_moved)
        {
          keys_moved = false;
          float wy0 = ImGui::GetWindowPos().y, wy1 = wy0 + ImGui::GetWindowHeight();
          if (mn.y < wy0 + 8.0f * s || mx.y > wy1 - 8.0f * s)
          {
            ImGui::SetScrollFromPosY((mn.y + mx.y) * 0.5f - wy0, 0.5f);
          }
        }
      }
      float h = Eased(id, on, 22.0f);
      float cy = (mn.y + mx.y) * 0.5f;
      if (h > 0.01f)
      {
        SkewQuad(dl, ImVec2(mn.x + 8.0f * s, mn.y + 3.0f * s), ImVec2(mx.x, mx.y - 3.0f * s),
                 ui::Fade(ui::kBlood, 0.85f * h * ra), ui::Fade(ui::kBlood, 0.35f * h * ra));
        float nudge = 3.0f * s * (0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 7.0f));
        Chevron(dl, ImVec2(mn.x + 18.0f * s + nudge, cy), 7.0f * s, ui::Fade(ui::kWhite, h * ra), 2.6f * s);
      }
      float dim = enabled ? 1.0f : 0.38f;
      float label_x1 = rx1 - 16.0f * s - ValueWidth() - 12.0f * s;
      const float label_x0 = mn.x + 36.0f * s;
      const ImVec2 ts = ui::TextSize(FontKind::kDisplay, label);
      const float fit = std::clamp((label_x1 - label_x0) / std::max(ts.x, 1.0f), 0.76f, 1.0f);
      dl->PushClipRect(ImVec2(mn.x, mn.y), ImVec2(label_x1, mx.y), true);
      dl->AddText(ui::Font(FontKind::kDisplay), ui::FontSize(FontKind::kDisplay) * fit,
                  ImVec2(label_x0, cy - ts.y * fit * 0.5f),
                  ui::Fade(ui::Mix(ui::kPaper, ui::kWhite, h), (0.82f + 0.18f * h) * dim * ra), label);
      dl->PopClipRect();
      return {on, h, mn, mx};
    }

    // An invisible button over the row; true when clicked (and `live`).
    bool RowButton(const char *id, const RowState &r, bool live)
    {
      ImGui::PushID(id);
      ImGui::SetCursorScreenPos(r.mn);
      bool press = ImGui::InvisibleButton("##row", ImVec2(r.mx.x - r.mn.x, r.mx.y - r.mn.y)) && live;
      bool hovered = live && ImGui::IsItemHovered();
      ImGui::PopID();
      if (hovered)
      {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      }
      return press;
    }

    // A choice as the game's: "< VALUE >". A click on the left arrow's side steps back, elsewhere on the row forward;
    // Left / Right and Enter on the selected row. The one picked, -1: none.
    int ChoiceRow(const char *id, const char *label, const char *help, std::initializer_list<const char *> choices,
                  int chosen, bool enabled = true)
    {
      RowState r = RowBase(id, label, help, enabled);
      float s = ui::Scale(), row_h = RowHeight();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      std::vector<const char *> names(choices);
      int n = int(names.size());
      float vw = ValueWidth(), vx1 = rx1 - 16.0f * s, vx0 = vx1 - vw, cy = ry + row_h * 0.5f;
      bool live = rlive && enabled;
      int dir = 0;
      if (RowButton(id, r, live))
      {
        dir = ImGui::GetIO().MousePos.x < vx0 + vw * 0.3f ? -1 : 1;
      }
      if (r.on && live)
      {
        dir = step ? step : (activate ? 1 : dir);
      }
      int picked = -1;
      if (dir && n > 0)
      {
        picked = chosen < 0 ? (dir > 0 ? 0 : n - 1) : (chosen + dir + n) % n;
      }
      float tri = 11.0f * s, dim = enabled ? 1.0f : 0.38f;
      ImU32 tc = ui::Fade(ui::kPaper, (0.35f + 0.65f * r.h) * dim * ra);
      Tri(dl, ImVec2(vx0 + tri * 0.5f, cy), -1.0f, tri, tc);
      Tri(dl, ImVec2(vx1 - tri * 0.5f, cy), 1.0f, tri, tc);
      std::string value = Upper(chosen >= 0 && chosen < n ? names[chosen] : "-");
      ImVec2 ts = ui::SpacedSize(FontKind::kDisplay, value.c_str(), 0.06f);
      dl->PushClipRect(ImVec2(vx0 + tri * 1.5f, r.mn.y), ImVec2(vx1 - tri * 1.5f, r.mx.y), true);
      ui::Spaced(dl, FontKind::kDisplay, ImVec2(std::max(vx0 + tri * 1.5f, (vx0 + vx1 - ts.x) * 0.5f), cy - ts.y * 0.5f),
                 ui::Fade(ui::Mix(ui::kPaper, ui::kWhite, r.h), dim * ra), value.c_str(), 0.06f);
      dl->PopClipRect();
      ry += row_h;
      return picked;
    }

    // Off / On; true when switched (`out` has the new state).
    bool ToggleRow(const char *id, const char *label, const char *help, bool value, bool *out, bool enabled = true)
    {
      int clicked = ChoiceRow(id, label, help, {L("Off", "Выкл"), L("On", "Вкл")}, value ? 1 : 0, enabled);
      if (clicked < 0 || (clicked == 1) == value)
      {
        return false;
      }
      *out = clicked == 1;
      return true;
    }

    // A step of about a twentieth of [lo, hi], rounded to 1, 2 or 5 times a power of ten.
    static double NiceStep(double lo, double hi)
    {
      double raw = (hi - lo) / 20.0;
      double p = std::pow(10.0, std::floor(std::log10(raw)));
      double m = raw / p;
      return (m <= 1.0 ? 1.0 : m <= 2.0 ? 2.0 : m <= 5.0 ? 5.0 : 10.0) * p;
    }

    // The game's meter and the value's `text` at the right; dragged, clicked, or Left / Right on the selected row.
    // True when moved.
    bool SliderRow(const char *id, const char *label, const char *help, double &value, double lo, double hi,
                   const char *text, double shown, double increment, bool enabled = true)
    {
      RowState r = RowBase(id, label, help, enabled);
      float s = ui::Scale(), row_h = RowHeight();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      float vw = ValueWidth(), vx1 = rx1 - 16.0f * s, vx0 = vx1 - vw, cy = ry + row_h * 0.5f;
      float num_w = 84.0f * s, mx0 = vx0, mx1 = vx1 - num_w - 12.0f * s;
      bool live = rlive && enabled;
      ImGui::PushID(id);
      ImGui::SetCursorScreenPos(ImVec2(mx0 - 6.0f * s, r.mn.y));
      ImGui::InvisibleButton("##meter", ImVec2(mx1 - mx0 + 12.0f * s, row_h));
      bool active = live && ImGui::IsItemActive();
      bool hovered = live && ImGui::IsItemHovered();
      ImGui::PopID();
      if (hovered || active)
      {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      }
      bool changed = false;
      if (active)
      {
        double t = std::clamp(double(ImGui::GetIO().MousePos.x - mx0) / double(mx1 - mx0), 0.0, 1.0);
        double v = lo + (hi - lo) * t;
        if (v != value)
        {
          value = v;
          changed = true;
        }
      }
      if (r.on && live && step)
      {
        double k = NiceStep(lo, hi);
        double v = std::clamp((std::round(value / k) + double(step)) * k, lo, hi);
        if (v != value)
        {
          value = v;
          changed = true;
        }
      }
      if (changed) value = std::clamp(std::round(value / increment) * increment, lo, hi);
      float dim = enabled ? 1.0f : 0.38f;
      float t = float(std::clamp((value - lo) / (hi - lo), 0.0, 1.0));
      float bh = 11.0f * s;
      ImU32 on = ui::Fade(ui::Mix(ui::kPaper, ui::kWhite, r.h), dim * ra);
      ImU32 off = r.h > 0.5f ? ui::Fade(IM_COL32(0, 0, 0, 255), 0.4f * ra) : ui::Fade(ui::kPaper, 0.3f * dim * ra);
      Meter(dl, ImVec2(mx0, cy - bh), ImVec2(mx1, cy + bh), t, on, off, on);
      if (live)
      {
        ImGui::PushID(id);
        ImGui::SetCursorScreenPos(ImVec2(vx1 - num_w, cy - ImGui::GetFrameHeight() * 0.5f));
        ImGui::SetNextItemWidth(num_w);
        float half = ImGui::GetFrameHeight() * 0.5f;
        ImVec2 edge(vx1 - num_w - 4*s, cy - half);
        SkewQuad(dl, edge, ImVec2(vx1, cy + half), IM_COL32(61, 40, 35, 250), IM_COL32(30, 20, 19, 250));
        SkewQuad(dl, edge, ImVec2(edge.x + 3*s, cy + half), ui::kBlood, ui::kBlood);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ui::kPaper);
        ImGui::PushStyleColor(ImGuiCol_Border, on);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        double typed = value * shown;
        if (ImGui::InputDouble("##value", &typed, 0, 0, shown == 100 ? "%.6g%%" : "%.6g", ImGuiInputTextFlags_EnterReturnsTrue) && std::isfinite(typed))
        {
          value = std::clamp(typed / shown, lo, hi);
          changed = true;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
        ImGui::PopID();
      }
      else
      {
        ImVec2 ts = ui::TextSize(FontKind::kDisplay, text);
        ui::Text(dl, FontKind::kDisplay, ImVec2(vx1 - ts.x, cy - ts.y * 0.5f),
                 ui::Fade(ui::Mix(ui::kPaper, ui::kWhite, r.h), (0.82f + 0.18f * r.h) * dim * ra), text);
      }
      ry += row_h;
      return changed;
    }

    // A figure the game thread read, at the right.
    void ValueRow(const char *id, const char *label, const std::string &value)
    {
      RowState r = RowBase(id, label, nullptr);
      float s = ui::Scale(), row_h = RowHeight();
      ImVec2 ts = ui::TextSize(FontKind::kDisplay, value.c_str());
      ui::Text(ImGui::GetWindowDrawList(), FontKind::kDisplay,
               ImVec2(rx1 - 16.0f * s - ts.x, ry + (row_h - ts.y) * 0.5f),
               ui::Fade(ui::Mix(ui::kEmber, ui::kWhite, r.h), ra), value.c_str());
      ry += row_h;
    }

    // A row that does something: `action` in capitals with an arrow at the right. True when clicked, or Enter /
    // Right on the selected row.
    bool ActionRow(const char *id, const char *label, const char *help, const char *action, bool enabled = true)
    {
      RowState r = RowBase(id, label, help, enabled);
      float s = ui::Scale(), row_h = RowHeight();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      bool live = rlive && enabled;
      bool go = RowButton(id, r, live) || (r.on && live && (activate || step > 0));
      std::string text = Upper(action) + "  \xE2\x80\xBA"; // ›
      ImVec2 ts = ui::SpacedSize(FontKind::kDisplay, text.c_str(), 0.06f);
      float x = rx1 - 16.0f * s - ts.x, cy = ry + row_h * 0.5f, dim = enabled ? 1.0f : 0.38f;
      ui::Spaced(dl, FontKind::kDisplay, ImVec2(x, cy - ts.y * 0.5f),
                 ui::Fade(ui::Mix(ui::kPaper, ui::kWhite, r.h), dim * ra), text.c_str(), 0.06f);
      if (r.h > 0.01f && enabled)
      {
        dl->AddRectFilled(ImVec2(x, cy + ts.y * 0.5f + 1.0f * s), ImVec2(x + ts.x, cy + ts.y * 0.5f + 3.0f * s),
                          ui::Fade(ui::kWhite, r.h * ra));
      }
      ry += row_h;
      return go;
    }

    // A line of small print under the rows.
    void Note(const char *text)
    {
      float s = ui::Scale();
      ry = Wrapped(ImGui::GetWindowDrawList(), FontKind::kSmall, ImVec2(rx0 + 36.0f * s, ry + 10.0f * s),
                   rx1 - rx0 - 52.0f * s, ui::Fade(ui::kDust, ra), text) +
           12.0f * s;
    }

    void StartRows(ImVec2 o, float w, float a, bool live)
    {
      rx0 = o.x;
      rx1 = o.x + w;
      ry = ry_top = o.y;
      ra = a;
      rlive = live;
      group_meta = nullptr;
    }

    // A scrolling child window over [mn, mx] (ImGui keeps where it was);
    // `draw(origin, width)` draws from its top and returns the y under what
    // it drew. What is scrolled past fades out.
    template <typename Draw>
    void Scrolling(const char *id, ImVec2 mn, ImVec2 mx, Draw draw)
    {
      float s = ui::Scale();
      ImGui::SetCursorScreenPos(mn);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 5.0f * s);
      ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.0f);
      ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ui::Fade(ui::kWhite, 0.0f));
      ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ui::Fade(ui::kBlood, 0.6f));
      ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ui::Fade(ui::kBlood, 0.8f));
      ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, ui::kBlood);
      if (ImGui::BeginChild(id, ImVec2(mx.x - mn.x, mx.y - mn.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground))
      {
        ImVec2 o = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x - 14.0f * s;
        float bottom = draw(o, w);
        ImGui::SetCursorScreenPos(ImVec2(o.x, bottom));
        ImGui::Dummy(ImVec2(1.0f, 4.0f * s));
        const float fade = 28.0f * s;
        ImDrawList *dl = ImGui::GetWindowDrawList();
        float wx0 = ImGui::GetWindowPos().x - 20.0f * s, wx1 = ImGui::GetWindowPos().x + w + 20.0f * s,
              wy0 = ImGui::GetWindowPos().y, wy1 = wy0 + ImGui::GetWindowHeight();
        float above = ui::Clamp01(ImGui::GetScrollY() / fade),
              below = ui::Clamp01((ImGui::GetScrollMaxY() - ImGui::GetScrollY()) / fade);
        ImU32 clear = ui::Fade(ui::kInk, 0.0f);
        if (above > 0.0f)
        {
          ImU32 top = ui::Fade(ui::kInk, 0.92f * content_alpha * above);
          dl->AddRectFilledMultiColor(ImVec2(wx0, wy0), ImVec2(wx1, wy0 + fade), top, top, clear, clear);
        }
        if (below > 0.0f)
        {
          ImU32 low = ui::Fade(ui::kInk, 0.92f * content_alpha * below);
          dl->AddRectFilledMultiColor(ImVec2(wx0, wy1 - fade), ImVec2(wx1, wy1), clear, clear, low, low);
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleColor(4);
      ImGui::PopStyleVar(3);
    }

    // A child window over [mn, mx] for ImGui's own widgets in the theme's colours.
    template <typename Draw>
    void Themed(const char *id, ImVec2 mn, ImVec2 mx, float a, Draw draw)
    {
      ImGui::SetCursorScreenPos(mn);
      PushTheme(a);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      bool shown = ImGui::BeginChild(id, ImVec2(mx.x - mn.x, mx.y - mn.y), ImGuiChildFlags_None,
                                     ImGuiWindowFlags_NoBackground);
      ImGui::PopStyleVar();
      if (shown)
      {
        draw();
      }
      ImGui::EndChild();
      PopTheme();
    }

    std::string SettingNumber(double value)
    {
      char text[32];
      std::snprintf(text, sizeof(text), "%.9g", value);
      return text;
    }

#define SETTING_NUMBER(key) {#key, SettingNumber(REXCVAR_GET(key))}
#define SETTING_INT(key) {#key, std::to_string(int(REXCVAR_GET(key)))}
#define SETTING_BOOL(key) {#key, REXCVAR_GET(key) ? "true" : "false"}

    portsettings::Values GraphicsSettings()
    {
      return {SETTING_NUMBER(ao2_native_gpu_resolution_scale),
              {"ao2_aspect_ratio", "\"" + std::string(REXCVAR_GET(ao2_aspect_ratio)) + "\""},
              SETTING_BOOL(ao2_fps_unlock), SETTING_INT(ao2_fps_target), SETTING_INT(ao2_fps_overlay),
              SETTING_BOOL(ao2_vsync), SETTING_INT(ao2_anisotropy), SETTING_NUMBER(ao2_sharpen),
              SETTING_NUMBER(ao2_brightness), SETTING_NUMBER(ao2_contrast),
              SETTING_NUMBER(ao2_saturation),
              SETTING_INT(ao2_antialiasing), SETTING_INT(ao2_ambient_occlusion), SETTING_BOOL(ao2_depth_of_field),
              SETTING_NUMBER(ao2_motion_blur), SETTING_NUMBER(ao2_fov)};
    }

    portsettings::Values AudioSettings()
    {
      return {SETTING_NUMBER(ao2_volume), SETTING_BOOL(ao2_audio_mute), SETTING_BOOL(ao2_audio_background_mute),
              SETTING_NUMBER(ao2_volume_speech), SETTING_NUMBER(ao2_volume_effects), SETTING_NUMBER(ao2_volume_music),
              SETTING_NUMBER(ao2_subtitles_scale), SETTING_BOOL(ao2_subtitles),
              {"ao2_subtitles_language", "\"" + std::string(REXCVAR_GET(ao2_subtitles_language)) + "\""},
              SETTING_BOOL(ao2_achievement_notices), SETTING_NUMBER(ao2_achievement_sound)};
    }

    portsettings::Values MouseSettings()
    {
      return {SETTING_NUMBER(ao2_mouse_sensitivity), SETTING_NUMBER(ao2_mouse_zoom_sensitivity),
              SETTING_NUMBER(ao2_mouse_stick_sensitivity), SETTING_BOOL(ao2_mouse_invert_y),
              SETTING_BOOL(ao2_mouse_dash_smooth), SETTING_BOOL(ao2_aim_toggle), SETTING_NUMBER(ao2_camera_shake),
              SETTING_BOOL(ao2_mouse_aim)};
    }

    portsettings::Values GameplayInputSettings()
    {
      return {SETTING_BOOL(ao2_story_dlc), SETTING_BOOL(ao2_auto_skip_cutscenes), SETTING_BOOL(ao2_keyboard_prompts)};
    }

#undef SETTING_NUMBER
#undef SETTING_INT
#undef SETTING_BOOL

    // --- Display: the frame rate, the picture's resolution, the decoupled simulation.
    float DrawDisplay(ImVec2 o, float w, float a, bool live)
    {
      const auto before = GraphicsSettings();
      StartRows(o, w, a, live);
      const char *saved = L("SAVED  ·  GRAPHICS.TOML", "СОХРАНЯЕТСЯ  ·  GRAPHICS.TOML");
      BeginRows(L("RENDER RESOLUTION", "РАЗРЕШЕНИЕ РЕНДЕРА"), saved);
      AO2_SLIDER_ROW(ao2_native_gpu_resolution_scale, L("Render scale", "Масштаб разрешения"),
                     L("Renders the game's 1280x720 picture this many times larger. Costs GPU time.",
                       "Картинка игры 1280x720 рендерится во столько раз крупнее. Нагружает видеокарту."),
                     1.0, 4.0, "x%.2f", 0.25, 1.0, true);
      EndRows();

      BeginRows(L("DISPLAY", "ЭКРАН"), saved);
      {
        static const char *const aspects[] = {"auto", "16:10", "16:9", "21:9"};
        const std::string current = REXCVAR_GET(ao2_aspect_ratio);
        int index = 0;
        for (int i = 1; i < int(std::size(aspects)); ++i)
        {
          if (current == aspects[i])
            index = i;
        }
        const int picked = ChoiceRow("aspect_ratio", L("Aspect ratio", "Соотношение сторон"),
                                     L("Auto follows the game window.", "«Авто» следует за окном игры."),
                                     {L("Auto", "Авто"), "16:10", "16:9", "21:9"}, index);
        if (picked >= 0 && picked != index)
          REXCVAR_SET(ao2_aspect_ratio, std::string(aspects[picked]));
      }
      EndRows();

      BeginRows(L("FRAME RATE", "ЧАСТОТА КАДРОВ"), saved);
      {
        const int mode = ao2::perf::GetMode();
        const int picked = ChoiceRow("fps_counter", L("FPS counter", "Счётчик FPS"),
                                     L("Shows the frame rate and optional performance details.",
                                       "Показывает частоту кадров и подробную статистику."),
                                     {L("Off", "Выкл"), "FPS", L("Detailed", "Подробно")}, mode);
        if (picked >= 0 && picked != mode)
          ao2::perf::SetMode(picked);
      }
      AO2_TOGGLE_ROW(ao2_fps_unlock, L("Unlocked frame rate", "Без ограничения 30 FPS"),
                     L("The game runs faster than the console's 30 frames a second, up to the limit below.",
                       "Игра идёт быстрее консольных 30 кадров в секунду, до предела ниже."),
                     true);
      AO2_SLIDER_ROW(ao2_fps_target, L("FPS limit", "Предел FPS"), L("The maximum frame rate.", "Наибольшая частота кадров."),
                     30.0, 360.0, "%.0f", 1.0, 1.0, REXCVAR_GET(ao2_fps_unlock));
      AO2_TOGGLE_ROW(ao2_vsync, L("Vertical sync", "Вертикальная синхронизация"),
                     L("Frames are shown on the display's refresh: no tearing, a little more latency.",
                       "Кадры выводятся по обновлению экрана: без разрывов, но чуть больше задержка."),
                     true);
      EndRows();


      portsettings::SaveChanges("graphics.toml", before, GraphicsSettings());
      return ry;
    }

    // --- Graphics: the picture and the game's effects.
    float DrawGraphics(ImVec2 o, float w, float a, bool live)
    {
      const auto before = GraphicsSettings();
      StartRows(o, w, a, live);
      if (TakeReset())
      {
        REXCVAR_SET(ao2_anisotropy, 0);
        REXCVAR_SET(ao2_sharpen, 0.0);
        REXCVAR_SET(ao2_brightness, 1.0);
        REXCVAR_SET(ao2_contrast, 1.0);
        REXCVAR_SET(ao2_saturation, 1.0);
        REXCVAR_SET(ao2_antialiasing, 1);
        REXCVAR_SET(ao2_ambient_occlusion, 0);
        REXCVAR_SET(ao2_depth_of_field, true);
        REXCVAR_SET(ao2_motion_blur, 1.0);
        REXCVAR_SET(ao2_fov, 70.0);
      }
      const char *saved = L("SAVED  ·  GRAPHICS.TOML", "СОХРАНЯЕТСЯ  ·  GRAPHICS.TOML");
      BeginRows(L("PICTURE", "КАРТИНКА"), saved);
      {
        static const int kAniso[] = {0, 2, 4, 8, 16};
        int now = REXCVAR_GET(ao2_anisotropy), chosen = 0;
        for (int i = 0; i < 5; ++i)
        {
          chosen = now >= kAniso[i] ? i : chosen;
        }
        int clicked = ChoiceRow("ao2_anisotropy", L("Anisotropic filtering", "Анизотропная фильтрация"),
                                L("Textures stay sharp at a glancing angle (floors, walls far away). Costs little.",
                                  "Текстуры остаются чёткими под острым углом (пол, дальние стены). Почти бесплатно."),
                                {L("Game", "Игра"), "x2", "x4", "x8", "x16"}, chosen);
        if (clicked >= 0 && clicked != chosen)
        {
          REXCVAR_SET(ao2_anisotropy, kAniso[clicked]);
        }
      }
      AO2_SLIDER_ROW(ao2_sharpen, L("Sharpening", "Резкость"),
                     L("Contrast-adaptive sharpening of the picture (0 = off).",
                       "Адаптивное повышение резкости картинки (0 - выкл)."),
                     0.0, 1.0, "%.0f%%", 0.05, 100.0, true);
      AO2_SLIDER_ROW(ao2_brightness, L("Brightness", "Яркость"),
                     L("1 is the game's picture; higher lifts the shadows.",
                       "1 - как в игре; больше - светлее тени."),
                     0.5, 2.0, "%.2f", 0.05, 1.0, true);
      AO2_SLIDER_ROW(ao2_contrast, L("Contrast", "Контраст"), L("1 is the game's picture.", "1 - как в игре."), 0.5,
                     1.5, "%.2f", 0.05, 1.0, true);
      AO2_SLIDER_ROW(ao2_saturation, L("Colour saturation", "Насыщенность"),
                     L("0 is black and white, 1 the game's colours.", "0 - чёрно-белая, 1 - цвета игры."), 0.0, 2.0,
                     "%.2f", 0.05, 1.0, true);
      EndRows();

      BeginRows(L("EFFECTS", "ЭФФЕКТЫ"), saved);
      {
        int now = std::clamp(int(REXCVAR_GET(ao2_antialiasing)), 0, 2);
        int clicked = ChoiceRow("ao2_antialiasing", L("Anti-aliasing", "Сглаживание"),
                                L("Smooths the stepped edges. Game: the game's own edge blur; FXAA: the port's, "
                                  "sharper and over the whole scene (not the HUD). Render scale above 1 smooths too.",
                                  "Сглаживает «лесенку» на краях. Игра: собственное размытие краёв игры; FXAA: "
                                  "сглаживание порта, чётче и по всей сцене (не по HUD). Масштаб разрешения выше 1 "
                                  "тоже сглаживает."),
                                {L("Off", "Выкл"), L("Game", "Игра"), "FXAA"}, now);
        if (clicked >= 0 && clicked != now)
        {
          REXCVAR_SET(ao2_antialiasing, clicked);
        }
      }
      {
        int now = std::clamp(int(REXCVAR_GET(ao2_ambient_occlusion)), 0, 2);
        int clicked = ChoiceRow("ao2_ambient_occlusion", L("Ambient occlusion", "Затенение (AO)"),
                                L("Soft shadows in corners, creases and under objects (the port's, screen-space; "
                                  "the console game has none). Costs some GPU time.",
                                  "Мягкие тени в углах, складках и под предметами (своё у порта, экранное; на "
                                  "консоли его нет). Немного нагружает видеокарту."),
                                {L("Off", "Выкл"), L("Normal", "Обычное"), L("Strong", "Сильное")}, now);
        if (clicked >= 0 && clicked != now)
        {
          REXCVAR_SET(ao2_ambient_occlusion, clicked);
        }
      }
      AO2_TOGGLE_ROW(ao2_depth_of_field, L("Depth of field", "Глубина резкости"),
                     L("The game's blur in front of and behind what is in focus: when aiming and in the scenes.",
                       "Размытие игры перед фокусом и за ним: при прицеливании и в роликах."),
                     true);
      AO2_SLIDER_ROW(ao2_motion_blur, L("Motion blur", "Размытие в движении"),
                     L("The game's blur of fast camera turns and moves. 100% is the game's, 0 is off.",
                       "Размытие игры при быстрых поворотах и движении камеры. 100% - как в игре, 0 - выкл."),
                     0.0, 2.0, "%.0f%%", 0.05, 100.0, true);
      AO2_SLIDER_ROW(ao2_fov, L("Field of view", "Поле зрения (FOV)"),
                     L("The camera's horizontal angle on foot, 70 is the game's. Aiming widens alike; the scenes "
                       "keep theirs.",
                       "Горизонтальный угол камеры пешком, 70 - как в игре. Прицел расширяется так же; ролики не "
                       "меняются."),
                     50.0, 120.0, "%.0f", 1.0, 1.0, true);
      EndRows();
      portsettings::SaveChanges("graphics.toml", before, GraphicsSettings());
      return ry;
    }

    // --- Sound: the game's output (audio_settings.cpp).
    float DrawSound(ImVec2 o, float w, float a, bool live)
    {
      const auto before = AudioSettings();
      StartRows(o, w, a, live);
      if (TakeReset())
      {
        REXCVAR_SET(ao2_volume, 1.0);
        REXCVAR_SET(ao2_audio_mute, false);
        REXCVAR_SET(ao2_volume_speech, 1.0);
        REXCVAR_SET(ao2_volume_effects, 1.0);
        REXCVAR_SET(ao2_volume_music, 1.0);
      }
      bool muted = REXCVAR_GET(ao2_audio_mute);
      const char *saved = L("SAVED  ·  AUDIO.TOML", "СОХРАНЯЕТСЯ  ·  AUDIO.TOML");
      BeginRows(L("VOLUME", "ГРОМКОСТЬ"), saved);
      AO2_SLIDER_ROW(ao2_volume, L("Volume", "Громкость"),
                     L("The game's whole sound. Above 100% loud peaks are cut.",
                       "Весь звук игры. Выше 100% громкие пики срезаются."),
                     0.0, 1.5, "%.0f%%", 0.01, 100.0, !muted);
      AO2_TOGGLE_ROW(ao2_audio_mute, L("Mute", "Без звука"), L("No sound at all.", "Звук полностью выключен."), true);
      AO2_TOGGLE_ROW(ao2_audio_background_mute, L("Mute in the background", "Без звука в фоне"),
                     L("The sound fades out while the game's window is not in focus (Alt+Tab).",
                       "Звук затихает, пока окно игры не в фокусе (Alt+Tab)."),
                     !muted);
      EndRows();

      BeginRows(L("CHANNELS", "КАНАЛЫ"), saved);
      AO2_SLIDER_ROW(ao2_volume_speech, L("Speech", "Речь"),
                     L("Dialogue, the scenes' lines and the radio.", "Диалоги, реплики в сценах и рация."), 0.0, 1.0,
                     "%.0f%%", 0.01, 100.0, !muted);
      AO2_SLIDER_ROW(ao2_volume_effects, L("Sound effects", "Звуковые эффекты"),
                     L("Shots, explosions, steps, the world and the menus' sounds.",
                       "Выстрелы, взрывы, шаги, окружение и звуки меню."),
                     0.0, 1.0, "%.0f%%", 0.01, 100.0, !muted);
      AO2_SLIDER_ROW(ao2_volume_music, L("Music", "Музыка"),
                     L("The score and the stingers.", "Саундтрек и музыкальные акценты."), 0.0, 1.0, "%.0f%%", 0.01,
                     100.0, !muted);
      EndRows();
      Note(L("A few of the partner's and the enemies' calls go past the speech slider, only the volume moves them.",
             "Часть реплик напарника и врагов идёт мимо ползунка речи: их меняет только общая громкость."));
      portsettings::SaveChanges("audio.toml", before, AudioSettings());
      return ry;
    }

    // --- Controls: the mouse and the camera.
    float DrawControls(ImVec2 o, float w, float a, bool live)
    {
      const auto before = MouseSettings();
      StartRows(o, w, a, live);
      if (TakeReset())
      {
        REXCVAR_SET(ao2_mouse_sensitivity, 2.0);
        REXCVAR_SET(ao2_mouse_zoom_sensitivity, 1.0);
        REXCVAR_SET(ao2_mouse_stick_sensitivity, 1.0);
        REXCVAR_SET(ao2_mouse_invert_y, false);
        REXCVAR_SET(ao2_mouse_dash_smooth, true);
        REXCVAR_SET(ao2_aim_toggle, false);
        REXCVAR_SET(ao2_camera_shake, 0.5);
      }
      BeginRows(L("MOUSE", "МЫШЬ"), L("SAVED  ·  MAPPING.TOML", "СОХРАНЯЕТСЯ  ·  MAPPING.TOML"));
      AO2_TOGGLE_ROW(ao2_mouse_aim, L("Mouse aiming", "Прицеливание мышью"),
                     L("Turns the camera directly with the mouse.", "Мышь поворачивает камеру напрямую."), true);
      AO2_SLIDER_ROW(ao2_mouse_sensitivity, L("Sensitivity", "Чувствительность"),
                     L("How fast the mouse turns the camera.", "Как быстро мышь поворачивает камеру."), 0.1, 10.0, "%.2f",
                     0.01, 1.0, true);
      AO2_SLIDER_ROW(ao2_mouse_zoom_sensitivity, L("Zoomed sensitivity", "Чувствительность в прицеле"),
                     L("Mouse speed while aiming, relative to the normal speed.",
                       "Скорость мыши при прицеливании относительно обычной."),
                     0.1, 3.0, "%.2f", 0.01, 1.0, true);
      AO2_SLIDER_ROW(ao2_mouse_stick_sensitivity, L("Turret sensitivity", "Чувствительность турели"),
                     L("Adjusts how fast the turret turns when you move the mouse.", "Настраивает скорость поворота турели при движении мышью."),
                     0.25, 3.0, "%.2f", 0.01, 1.0, true);
      AO2_TOGGLE_ROW(ao2_mouse_invert_y, L("Invert Y axis", "Инверсия оси Y"),
                     L("Moving the mouse up looks down.", "Мышь вверх - взгляд вниз."), true);
      AO2_TOGGLE_ROW(ao2_mouse_dash_smooth, L("Smooth camera on the run", "Плавная камера на бегу"),
                     L("The camera turns smoothly while sprinting.", "Камера поворачивается плавно во время бега."), true);
      AO2_TOGGLE_ROW(ao2_aim_toggle, L("Toggle aim", "Прицел переключателем"),
                     L("Press the aim button once to start aiming and again to stop.",
                       "Одно нажатие кнопки прицела включает прицеливание, второе выключает."),
                     true);
      EndRows();

      BeginRows(L("CAMERA", "КАМЕРА"));
      AO2_SLIDER_ROW(ao2_camera_shake, L("Camera shake", "Тряска экрана"),
                     L("1 is the game's own shake, 0 turns it off. Always 0.5 in online co-op.",
                       "1 - как в игре, 0 - без тряски. В онлайн-коопе всегда 0.5."),
                     0.0, 1.0, "%.2f", 0.01, 1.0, true);
      EndRows();

      portsettings::SaveChanges("mapping.toml", before, MouseSettings());
      return ry;
    }

    // --- Game: cutscenes, subtitles, the achievement notice.
    float DrawGame(ImVec2 o, float w, float a, bool live)
    {
      const auto before = AudioSettings();
      const auto input_before = GameplayInputSettings();
      StartRows(o, w, a, live);
      const char *saved = L("SAVED  ·  AUDIO.TOML", "СОХРАНЯЕТСЯ  ·  AUDIO.TOML");
      bool subs = REXCVAR_GET(ao2_subtitles);
      BeginRows(L("SUBTITLES", "СУБТИТРЫ"), saved);
      AO2_TOGGLE_ROW(ao2_subtitles, L("Subtitles", "Субтитры"),
                     L("Subtitles for the voice lines.", "Субтитры к репликам."), true);
      {
        static const char *const kCodes[] = {"auto", "ru", "en"};
        std::string_view language = ao2::subs::LanguageSetting();
        int chosen = 0;
        for (int i = 0; i < int(std::size(kCodes)); ++i)
        {
          chosen = language == kCodes[i] ? i : chosen;
        }
        int clicked = ChoiceRow("subs_language", L("Subtitle language", "Язык субтитров"),
                                L("Auto follows Windows' language.", "«Авто» - как в Windows."),
                                {L("Auto", "Авто"), L("Russian", "Русские"), L("English", "Английские")},
                                chosen, subs);
        if (clicked >= 0 && clicked != chosen)
        {
          REXCVAR_SET(ao2_subtitles_language, std::string(kCodes[clicked]));
        }
      }
      {
        // Small, medium, large (ao2_subtitles_scale; saved in settings\audio.toml).
        static constexpr double kSizes[] = {0.8, 1.0, 1.3};
        double scale = REXCVAR_GET(ao2_subtitles_scale);
        int chosen = 0;
        for (int i = 1; i < 3; ++i)
        {
          if (std::fabs(kSizes[i] - scale) < std::fabs(kSizes[chosen] - scale))
          {
            chosen = i;
          }
        }
        int clicked = ChoiceRow("subs_size", L("Subtitle size", "Размер субтитров"),
                                L("The subtitles' text size.", "Размер текста субтитров."),
                                {L("Small", "Маленькие"), L("Medium", "Средние"), L("Large", "Большие")}, chosen, subs);
        if (clicked >= 0 && clicked != chosen)
        {
          REXCVAR_SET(ao2_subtitles_scale, kSizes[clicked]);
        }
      }
      EndRows();

      bool notices = REXCVAR_GET(ao2_achievement_notices);
      BeginRows(L("ACHIEVEMENT NOTICES", "УВЕДОМЛЕНИЯ О ДОСТИЖЕНИЯХ"), saved);
      AO2_TOGGLE_ROW(ao2_achievement_notices, L("Unlock notice", "Уведомление об открытии"),
                     L("The notice at the bottom of the screen when an achievement unlocks. Off: they still unlock, "
                       "silently.",
                       "Уведомление внизу экрана, когда открывается достижение. Выкл: открываются молча."),
                     true);
      AO2_SLIDER_ROW(ao2_achievement_sound, L("Notice sound", "Звук уведомления"),
                     L("Volume of the unlock sound. 0 turns it off.", "Громкость звука открытия. 0 - без звука."), 0.0,
                     1.0, "%.0f%%", 0.01, 100.0, notices);
      EndRows();
      BeginRows(L("CONTROLS AND CUTSCENES", "УПРАВЛЕНИЕ И РОЛИКИ"),
                L("SAVED  ·  MAPPING.TOML", "СОХРАНЯЕТСЯ  ·  MAPPING.TOML"));
      AO2_TOGGLE_ROW(ao2_keyboard_prompts, L("Keyboard prompts", "Подсказки клавиш"),
                     L("Shows keyboard prompts when using keyboard and mouse.",
                       "Показывает подсказки клавиш при игре с клавиатуры и мыши."), true);
      AO2_TOGGLE_ROW(ao2_story_dlc, L("DLC chapters after Chapter 5", "Главы DLC после главы 5"),
                     L("DLC conflicts with the main story and breaks its continuity. Online, both players must have DLC and enable this option.",
                       "Главы DLC противоречат сюжету и нарушают логику повествования. В сети обоим игрокам нужны DLC и включённая опция."), true);
      AO2_TOGGLE_ROW(ao2_auto_skip_cutscenes, L("Skip cutscenes automatically", "Пропускать ролики автоматически"),
                     L("Skips skippable cutscenes automatically.", "Автоматически пропускает ролики, которые можно пропустить."), true);
      EndRows();
      portsettings::SaveChanges("mapping.toml", input_before, GameplayInputSettings());
      portsettings::SaveChanges("audio.toml", before, AudioSettings());
      return ry;
    }

    float DrawDiagnostics(ImVec2 o, float w, float a, bool live, const uint8_t *base)
    {
      const auto before = GraphicsSettings();
      StartRows(o, w, a, live);
      BeginRows(L("PERFORMANCE OVERLAY", "ДИАГНОСТИКА ПРОИЗВОДИТЕЛЬНОСТИ"),
                L("SAVED  ·  GRAPHICS.TOML", "СОХРАНЯЕТСЯ  ·  GRAPHICS.TOML"));
      bool detailed;
      if (ToggleRow("detailed_fps", L("Detailed FPS overlay", "Подробный счётчик FPS"),
                    L("Adds frame times, GPU and CPU load, temperature and memory.",
                      "Добавляет время кадра, загрузку GPU и CPU, температуру и память."),
                    ao2::perf::GetMode() == ao2::perf::kDetailed, &detailed))
      {
        ao2::perf::SetMode(detailed ? ao2::perf::kDetailed : ao2::perf::kFps);
        portsettings::SaveChanges("graphics.toml", before, GraphicsSettings());
      }
      EndRows();

      bool decouple = REXCVAR_GET(ao2_decouple);
      BeginRows(L("ADVANCED FRAME PACING", "ПЛАВНОСТЬ · ДОПОЛНИТЕЛЬНО"),
                L("UNTIL THE GAME IS CLOSED  ·  LASTING: THE LAUNCHER", "ДО ЗАКРЫТИЯ ИГРЫ  ·  НАДОЛГО: В ЛАУНЧЕРЕ"));
      AO2_TOGGLE_ROW(ao2_decouple, L("Render apart from the simulation", "Рендер отдельно от симуляции"),
                     L("The game's simulation runs at its own rate, the picture at the frame rate.",
                       "Симуляция игры идёт со своей частотой, а картинка - с частотой кадров."),
                     true);
      AO2_SLIDER_ROW(ao2_sim_hz, L("Simulation rate", "Частота симуляции"),
                     L("Simulation steps per second.", "Шагов симуляции в секунду."), 20.0, 240.0,
                     L("%.0f Hz", "%.0f Гц"), 1.0, 1.0, decouple);
      AO2_TOGGLE_ROW(ao2_interp_camera, L("Camera between steps", "Камера между шагами"),
                     L("The camera moves every frame, between the simulation's steps.",
                       "Камера движется каждый кадр, между шагами симуляции."),
                     decouple);
      AO2_TOGGLE_ROW(ao2_interp_objects, L("Objects and poses between steps", "Объекты и позы между шагами"),
                     L("Characters and objects move every frame too.", "Персонажи и объекты тоже движутся каждый кадр."),
                     decouple);
      AO2_TOGGLE_ROW(ao2_predict_camera, L("Mouse turn prediction", "Предсказание поворота мыши"),
                     L("The mouse turns the picture at once, ahead of the simulation.",
                       "Мышь поворачивает картинку сразу, не дожидаясь симуляции."),
                     true);
      AO2_TOGGLE_ROW(ao2_decouple_world_time, L("The frame's world time", "Время мира кадра"),
                     L("Effects and materials are timed by the frame, not by the simulation's step.",
                       "Эффекты и материалы идут по времени кадра, а не шага симуляции."),
                     decouple);
      EndRows();

      const char *until = L("UNTIL THE GAME IS CLOSED", "ДО ЗАКРЫТИЯ ИГРЫ");
      BeginRows(L("CUTSCENES", "РОЛИКИ"), until);
      EndRows();

      BeginRows(L("NOTIFICATION TEST", "ПРОВЕРКА УВЕДОМЛЕНИЙ"), until);
      if (ActionRow("ach_test", L("Test notice", "Пробное уведомление"),
                    L("Plays the unlock notice with a sample achievement. Nothing is unlocked.",
                      "Проигрывает уведомление на примере. Ничего не открывается."),
                    L("Show", "Показать"), REXCVAR_GET(ao2_achievement_notices)))
      {
        ao2::ach::TestNotice();
        BeginClose();
      }
      EndRows();

      Snapshot snap;
      {
        std::lock_guard lock(g_snapshot_mutex);
        snap = g_snapshot;
      }
      if (!snap.valid)
      {
        return ry;
      }
      char text[128];
      BeginRows(L("STATE", "СОСТОЯНИЕ"));
      ValueRow("level", L("Level", "Уровень"), snap.level.empty() ? "-" : snap.level);
      if (snap.has_pawn)
      {
        std::snprintf(text, sizeof(text), "%d / %d", snap.health, snap.health_max);
        ValueRow("health", L("Health", "Здоровье"), text);
        std::snprintf(text, sizeof(text), "%.0f  %.0f  %.0f", snap.x, snap.y, snap.z);
        ValueRow("position", L("Position", "Позиция"), text);
      }
      else
      {
        ValueRow("pawn", L("Character", "Персонаж"), L("none (menu, loading or cutscene)", "нет (меню, загрузка или ролик)"));
      }
      std::snprintf(text, sizeof(text), "x%.2f", snap.time_dilation);
      ValueRow("dilation", "TimeDilation", text);
      std::snprintf(text, sizeof(text), "%u", base ? ao2::coop::SyncFrame(base) : 0);
      ValueRow("lockstep", L("Lockstep frame", "Кадр lockstep"), text);
      if (snap.has_pawn && ActionRow("copy_position", L("The position", "Позиция"),
                                     L("Copies the character's position (x y z) to the clipboard.",
                                       "Копирует позицию персонажа (x y z) в буфер обмена."),
                                     L("Copy", "Скопировать")))
      {
        std::snprintf(text, sizeof(text), "%.1f %.1f %.1f", snap.x, snap.y, snap.z);
        ImGui::SetClipboardText(text);
      }
      EndRows();
      return ry;
    }

    // --- Debug: the cheats.
    float DrawCheats(ImVec2 o, float w, float a, bool live, bool network)
    {
      StartRows(o, w, a, live);
      const char *single = L("Single player only: in online co-op it is off.",
                             "Только в одиночной игре: в онлайн-коопе выключено.");
      BeginRows(L("CHEATS", "ЧИТЫ"), L("UNTIL THE GAME IS CLOSED", "ДО ЗАКРЫТИЯ ИГРЫ"));
      AO2_TOGGLE_ROW(ao2_god_mode, L("God mode", "Бессмертие"), single, !network);
      AO2_TOGGLE_ROW(ao2_god_partner, L("The partner takes no damage", "Бессмертие напарника"), single, !network);
      AO2_TOGGLE_ROW(ao2_infinite_ammo, L("Infinite ammo", "Бесконечные патроны"), single, !network);
      {
        static const double kSpeeds[] = {0.1, 0.25, 0.5, 1.0, 2.0, 4.0};
        double speed = REXCVAR_GET(ao2_game_speed);
        int chosen = -1;
        for (int i = 0; i < int(std::size(kSpeeds)); ++i)
        {
          chosen = std::fabs(speed - kSpeeds[i]) < 0.001 ? i : chosen;
        }
        int clicked = ChoiceRow("game_speed", L("Game speed", "Скорость игры"),
                                L("WorldInfo.TimeDilation, as UE3's slomo. Single player only.",
                                  "WorldInfo.TimeDilation, как slomo в UE3. Только в одиночной игре."),
                                {"x0.1", "x0.25", "x0.5", "x1", "x2", "x4"}, chosen, !network);
        if (clicked >= 0)
        {
          REXCVAR_SET(ao2_game_speed, kSpeeds[clicked]);
        }
      }
      EndRows();

      return ry;
    }

    // --- Debug: every checkpoint by chapter.
    void Missions(bool network)
    {
      if (!scanned)
      {
        chapters = ScanCheckpoints();
        scanned = true;
      }
      float s = ui::Scale();
      if (network)
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::kRed);
        ImGui::TextWrapped("%s", L("Online co-op is on: a load on one machine desyncs the game. To start co-op from "
                                   "a checkpoint, use Debug → Network.",
                                   "Идёт онлайн-кооп: загрузка на одной машине рассинхронизирует игру. "
                                   "Старт с чекпоинта доступен в «Дебаг → Сеть»."));
        ImGui::PopStyleColor();
      }
      ImGui::SetNextItemWidth(320.0f * s);
      ImGui::InputTextWithHint("##filter", L("Search: 05_02, mall, hospital...", "Поиск: 05_02, mall, hospital..."),
                               filter, sizeof(filter));
      ImGui::SameLine();
      if (ImGui::Button(L("Refresh the list", "Обновить список")))
      {
        scanned = false;
      }
      if (!recent.empty())
      {
        ImGui::TextDisabled("%s", L("Recent:", "Недавние:"));
        for (const std::string &id : recent)
        {
          ImGui::SameLine();
          ImGui::PushID(id.c_str());
          ImGui::BeginDisabled(network);
          if (ImGui::SmallButton(id.c_str()))
          {
            Load(id);
            BeginClose();
          }
          ImGui::EndDisabled();
          ImGui::PopID();
        }
      }

      std::string needle = filter;
      std::transform(needle.begin(), needle.end(), needle.begin(), [](char c) { return char(std::tolower(uint8_t(c))); });
      float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetTextLineHeightWithSpacing() + 6.0f * s;
      bool load = false;
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 12.0f * s));
      if (ImGui::BeginChild("checkpoints", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders))
      {
        if (chapters.empty())
        {
          ImGui::TextDisabled("%s %s", L("No files in", "Нет файлов в"),
                              rex::path_to_utf8(g_data_root / "AO3Game" / "Checkpoints").c_str());
        }
        for (const Chapter &chapter : chapters)
        {
          int shown = 0;
          for (const Checkpoint &cp : chapter.checkpoints)
          {
            shown += Matches(cp, needle);
          }
          if (!shown)
          {
            continue;
          }
          std::string header = ChapterTitle(chapter) + "##" + chapter.prefix;
          if (!needle.empty())
          {
            ImGui::SetNextItemOpen(true);
          }
          if (!ImGui::CollapsingHeader(header.c_str()))
          {
            continue;
          }
          for (const Checkpoint &cp : chapter.checkpoints)
          {
            if (!Matches(cp, needle))
            {
              continue;
            }
            ImGui::PushID(cp.id.c_str());
            bool minor = cp.title.empty();
            if (minor)
            {
              ImGui::PushStyleColor(ImGuiCol_Text, ui::kMuted);
            }
            ImGui::Indent(12.0f * s);
            if (ImGui::Selectable(Label(cp).c_str(), selected == cp.id, ImGuiSelectableFlags_AllowDoubleClick))
            {
              selected = cp.id;
              load = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            }
            ImGui::Unindent(12.0f * s);
            if (minor)
            {
              ImGui::PopStyleColor();
            }
            ImGui::PopID();
          }
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleVar();

      ImGui::BeginDisabled(selected.empty() || network);
      std::string label = std::string(L("Load", "Загрузить")) + (selected.empty() ? "" : " " + selected);
      load |= ImGui::Button(label.c_str(), ImVec2(260.0f * s, 0.0f));
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (const Checkpoint *cp = selected.empty() ? nullptr : Find(selected))
      {
        ImGui::TextDisabled("%s", Label(*cp).c_str());
      }
      Hint(L("A double click loads too. When the game saves, the checkpoint becomes the profile's current one.",
             "Двойной щелчок тоже загружает. Сохранение игры запишет чекпоинт в профиль как текущий."));
      if (load && !selected.empty() && !network)
      {
        Load(selected);
        BeginClose();
      }
    }

    void SteamInvites(uint32_t players)
    {
      FlowSection(L("STEAM INVITATIONS", "ПРИГЛАШЕНИЯ STEAM"));
      if (!ao2::steam::Running())
      {
        Hint(L("Sign in to Steam before starting the game.", "Войдите в Steam перед запуском игры."));
        return;
      }
      if (players >= 2)
        return;

      static bool lobby_pending = false;
      if (players == 1)
      {
        if (ImGui::Button(L("Invite a Steam friend", "Пригласить друга из Steam")))
          lobby_pending = !ao2::steam::InviteFriends();
        if (lobby_pending)
          Hint(L("Lobby is getting ready. Try again shortly.", "Лобби создаётся. Попробуйте ещё раз через несколько секунд."));
        auto code = ao2::steam::JoinCode();
        if (!code.empty())
        {
          ImGui::Text(L("Your invite code: %s", "Ваш код приглашения: %s"), code.c_str());
          if (ImGui::Button(L("Copy invite code", "Скопировать код приглашения")))
            ImGui::SetClipboardText(code.c_str());
        }
        return;
      }
      lobby_pending = false;
      using ao2::steam::QuickStatus;
      auto quick = ao2::steam::QuickState();
      bool busy = quick == QuickStatus::Searching || quick == QuickStatus::Joining ||
                  ao2::steam::CodeJoinState() == ao2::steam::CodeJoin::kKnocking;
      ImGui::BeginDisabled(busy);
      if (ImGui::Button(L("Quick match", "Быстрая игра")))
        ao2::steam::QuickMatch();
      ImGui::SameLine();
      bool loading = ao2::steam::Refreshing();
      ImGui::BeginDisabled(loading);
      if (ImGui::Button(L("Refresh lobbies", "Обновить лобби")))
        ao2::steam::RefreshLobbies();
      ImGui::EndDisabled();
      if (quick == QuickStatus::Searching || loading)
        Hint(L("Looking for lobbies…", "Ищем лобби…"));
      else if (quick == QuickStatus::Joining)
        Hint(L("Waiting for an invitation…", "Ждём приглашения…"));
      else if (quick == QuickStatus::Failed)
        Hint(L("No available match. Try again.", "Не удалось найти игру. Повторите поиск."));
      static bool first = true;
      if (first && !busy && !loading)
      {
        first = false;
        ao2::steam::RefreshLobbies();
      }
      for (const auto &room : ao2::steam::Lobbies())
      {
        if (room.own || room.joined || room.versus || room.build != ao2::steam::kProtocol ||
            room.in_game || room.players < 1 || room.players >= room.max)
          continue;
        ImGui::PushID(std::to_string(room.id).c_str());
        if (ImGui::Button(L("Join", "Войти")))
          ao2::steam::JoinLobby(room.id);
        ImGui::SameLine();
        auto mission = ao2::steam::MissionName(room.map, false);
        std::string ping = room.ping < 0 ? "?" : std::to_string(room.ping);
        ImGui::Text("%s  %s  %d/%d  %s ms%s", room.name.c_str(), mission.c_str(), room.players, room.max,
                    ping.c_str(), room.is_private ? L(" (friends)", " (друзья)") : "");
        ImGui::PopID();
      }
      ImGui::EndDisabled();
      Hint(L("Create an online co-op lobby to invite a friend, or enter the host's code to join.",
             "Создайте лобби онлайн-кооператива, чтобы пригласить друга, или введите код хозяина для подключения."));
      using ao2::steam::CodeJoin;
      static char code[32] = {};
      static bool invalid = false;
      ImGui::BeginDisabled(busy);
      bool enter = ImGui::InputTextWithHint("##hostcode", "ABC-DEFG", code, sizeof(code), ImGuiInputTextFlags_EnterReturnsTrue);
      if (ImGui::IsItemEdited())
        invalid = false;
      if (ImGui::Button(L("Join by code", "Подключиться по коду")) || enter)
        invalid = !ao2::steam::JoinByCode(code);
      ImGui::EndDisabled();
      if (invalid)
        Hint(L("Check the seven characters of the code.", "Проверьте семь символов кода."));
      else
      {
        switch (ao2::steam::CodeJoinState())
        {
        case CodeJoin::kKnocking: Hint(L("Waiting for the host…", "Ждём ответа хозяина…")); break;
        case CodeJoin::kInvited: Hint(L("Invitation received. Joining…", "Приглашение получено. Подключаемся…")); break;
        case CodeJoin::kNoGame: Hint(L("Ask the host to create a lobby.", "Попросите хозяина создать лобби.")); break;
        case CodeJoin::kFull: Hint(L("The lobby is full.", "В лобби нет мест.")); break;
        case CodeJoin::kStarted: Hint(L("The match has started.", "Матч уже начался.")); break;
        case CodeJoin::kNoAnswer: Hint(L("No reply. Check the code with the host and retry.", "Нет ответа. Сверьте код с хозяином и повторите попытку.")); break;
        case CodeJoin::kOwnCode: Hint(L("Enter the host's code.", "Это ваш код. Введите код хозяина.")); break;
        case CodeJoin::kNone: break;
        }
      }
    }

    // --- Co-op: the session as the port sees it.
    void Coop(const uint8_t *base, bool network)
    {
      FlowSection(L("SESSION", "СЕССИЯ"));
      uint32_t players = base ? ao2::coop::SessionPlayers(base) : 0;
      const char *state = players >= 2   ? L("online co-op, the partner is connected", "онлайн-кооп, напарник подключён")
                          : players == 1 ? L("lobby: you host the game and wait for the partner",
                                             "лобби: вы ведёте игру, ждёте напарника")
                                         : L("not in an online game", "не в онлайн-игре");
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(network ? ui::kGreen : ui::kMuted), "%s", state);
      ImGui::TextDisabled(L("Players in the session: %u", "Игроков в сессии: %u"), players);
      if (REXCVAR_GET(ao2_net_mode) == "steam")
        SteamInvites(players);
      std::string players_key = REXCVAR_GET(ao2_players_key);
      std::string open_label =
          std::string(L("Players window", "Окно игроков")) + (players_key.empty() ? "" : "  (" + players_key + ")");
      if (ImGui::Button(open_label.c_str()))
      {
        BeginClose();
        ao2::invite::ShowPlayers();
      }
    }

    void NetworkDebug(const uint8_t *base, bool network)
    {
      float s = ui::Scale();
      FlowSection(L("SESSION DIAGNOSTICS", "ДИАГНОСТИКА СЕССИИ"));
      ImGui::TextDisabled(L("Lockstep frame: %u", "Кадр lockstep: %u"), base ? ao2::coop::SyncFrame(base) : 0);
      if (ImGui::Button(L("Invite everyone found", "Пригласить всех найденных")))
      {
        ao2::invite::InviteAll();
      }

      FlowSection(L("CO-OP TESTS", "ТЕСТЫ КООПЕРАТИВА"));
      ImGui::BeginDisabled(!network);
      if (ImGui::Button(L("The partner to me", "Напарника ко мне")))
      {
        ao2::coop::RequestTeleport();
        BeginClose();
      }
      ImGui::SameLine();
      if (ImGui::Button(L("Break the sync (test)", "Сбить синхрон (тест)")))
      {
        ao2::coop::RequestTestDesync(0);
        BeginClose();
      }
      ImGui::EndDisabled();
      std::string resync = ao2::coop::ResyncStatus();
      if (!resync.empty())
      {
        ImGui::TextDisabled("%s", resync.c_str());
      }
      std::string teleport = ao2::coop::TeleportStatus();
      if (!teleport.empty())
      {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", teleport.c_str());
      }
      Hint(L("The partner's character is put next to yours in about 0.75 s - on both machines on the same lockstep "
             "frame, so the game stays in sync. Online co-op only.",
             "Персонаж напарника встаёт рядом с вашим примерно через 0.75 с - на обеих машинах на одном кадре "
             "lockstep, так что игра не расходится. Только в онлайн-коопе."));

      FlowSection(L("CO-OP FROM A CHECKPOINT", "СТАРТ КООПА С ЧЕКПОИНТА"));
      std::string current = REXCVAR_GET(ao2_coop_start_checkpoint);
      if (!ImGui::IsAnyItemActive() || coop_checkpoint[0] == 0)
      {
        std::snprintf(coop_checkpoint, sizeof(coop_checkpoint), "%s", current.c_str());
      }
      ImGui::SetNextItemWidth(140.0f * s);
      if (ImGui::InputTextWithHint("##coopcp", "05_00", coop_checkpoint, sizeof(coop_checkpoint)))
      {
        REXCVAR_SET(ao2_coop_start_checkpoint, std::string(coop_checkpoint));
      }
      ImGui::SameLine();
      ImGui::BeginDisabled(selected.empty());
      std::string use = selected.empty() ? std::string(L("Use selected checkpoint", "Взять выбранный чекпоинт"))
                                         : std::string(L("Take ", "Взять ")) + selected;
      if (ImGui::Button(use.c_str()))
      {
        REXCVAR_SET(ao2_coop_start_checkpoint, selected);
        std::snprintf(coop_checkpoint, sizeof(coop_checkpoint), "%s", selected.c_str());
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button(L("Clear", "Сбросить")))
      {
        REXCVAR_SET(ao2_coop_start_checkpoint, std::string());
        coop_checkpoint[0] = 0;
      }
      Hint(L("Both players set the same checkpoint before the host presses Start Game: the first co-op game from "
             "the lobby starts from it, not from the save's checkpoint.",
             "Оба игрока ставят один и тот же чекпоинт до того, как хост нажмёт Start Game: первая "
             "кооп-игра из лобби начнётся с него, а не с чекпоинта сохранения."));

      FlowSection(L("LAST TRAVELS", "ПОСЛЕДНИЕ ПЕРЕХОДЫ"));
      std::vector<std::string> travels = ao2::console::Travels();
      if (travels.empty())
      {
        ImGui::TextDisabled("%s", L("None yet.", "Пока ни одного."));
      }
      for (auto it = travels.rbegin(); it != travels.rend() && it - travels.rbegin() < 5; ++it)
      {
        ImGui::TextDisabled("%s", it->c_str());
      }
    }

    // --- Debug: UE3's console.
    void Console(bool network)
    {
      float s = ui::Scale();
      std::vector<ao2::console::Entry> history = ao2::console::History();
      float footer = ImGui::GetFrameHeightWithSpacing() + (network ? ImGui::GetTextLineHeightWithSpacing() : 0.0f) +
                     4.0f * s;
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 12.0f * s));
      if (ImGui::BeginChild("history", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders))
      {
        if (history.empty())
        {
          ImGui::TextDisabled("%s", L("UE3 console commands go to the player's controller (ConsoleCommand),",
                                      "Команды консоли UE3 уходят контроллеру игрока (ConsoleCommand),"));
          ImGui::TextDisabled("%s", L("the engine's answer comes here and to console_cmd.log. The port's own: "
                                      "checkpoint <name>, travel <url>.",
                                      "ответ движка - сюда и в console_cmd.log. Свои: checkpoint <имя>, travel <url>."));
        }
        for (const ao2::console::Entry &e : history)
        {
          ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(e.ok ? ui::kAccentLight : ui::kRed), "> %s",
                             e.line.c_str());
          if (!e.answer.empty())
          {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::kMuted);
            ImGui::TextWrapped("%s", e.answer.c_str());
            ImGui::PopStyleColor();
          }
        }
        if (int(history.size()) != history_seen)
        {
          history_seen = int(history.size());
          ImGui::SetScrollHereY(1.0f);
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleVar();
      ImGui::BeginDisabled(network);
      ImGui::SetNextItemWidth(-170.0f * s);
      if (console_focus)
      {
        console_focus = false;
        ImGui::SetKeyboardFocusHere();
      }
      bool enter = ImGui::InputTextWithHint("##command", L("command", "команда"), command, sizeof(command),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine();
      bool run = ImGui::Button(L("Run", "Выполнить"), ImVec2(-1.0f, 0.0f));
      ImGui::EndDisabled();
      if ((enter || run) && command[0] && !network)
      {
        ao2::console::Queue(command);
        command[0] = 0;
        console_focus = true; // the field again
      }
      if (network)
      {
        Hint(L("The console is off in online co-op (a command on one machine desyncs the game).",
               "В онлайн-коопе консоль выключена (команда на одной машине рассинхронизирует игру)."));
      }
    }

    // The keys: arrows / D-pad pick the row and change it, Enter / A does it, Tab, Q / E and LB / RB the sections,
    // 1-8 a section, Y the section's standard settings, B closes. A gamepad's button shows its buttons in the
    // hints; a key or the mouse hides them again.
    void Keys(double now)
    {
      ImGuiIO &io = ImGui::GetIO();
      if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)
      {
        pad_input = false;
      }
      if (io.WantTextInput)
      {
        return;
      }
      bool pad = false, keys = false;
      auto key = [&](ImGuiKey k, bool repeat = true) {
        bool p = ImGui::IsKeyPressed(k, repeat);
        keys |= p;
        return p;
      };
      auto button = [&](ImGuiKey k, bool repeat = true) {
        bool p = ImGui::IsKeyPressed(k, repeat);
        pad |= p;
        return p;
      };
      if (tab == kTabDebug)
      {
        if (key(ImGuiKey_LeftBracket, false) | button(ImGuiKey_GamepadL2, false))
        {
          SetDebugPage(debug_page - 1);
        }
        if (key(ImGuiKey_RightBracket, false) | button(ImGuiKey_GamepadR2, false))
        {
          SetDebugPage(debug_page + 1);
        }
      }
      int n = std::max(rows_last, 1);
      const bool achievements = tab == kTabAchievements;
      if (key(ImGuiKey_DownArrow) | button(ImGuiKey_GamepadDpadDown) | button(ImGuiKey_GamepadLStickDown))
      {
        if (achievements && pad)
        {
          ao2::ach::ScrollBy(85.0f * ui::Scale());
        }
        sel = (sel + 1) % n;
        keys_moved = true;
      }
      if (key(ImGuiKey_UpArrow) | button(ImGuiKey_GamepadDpadUp) | button(ImGuiKey_GamepadLStickUp))
      {
        if (achievements && pad)
        {
          ao2::ach::ScrollBy(-85.0f * ui::Scale());
        }
        sel = (sel - 1 + n) % n;
        keys_moved = true;
      }
      if (key(ImGuiKey_LeftArrow) | button(ImGuiKey_GamepadDpadLeft) | button(ImGuiKey_GamepadLStickLeft))
      {
        step = -1;
      }
      if (key(ImGuiKey_RightArrow) | button(ImGuiKey_GamepadDpadRight) | button(ImGuiKey_GamepadLStickRight))
      {
        step = 1;
      }
      if (key(ImGuiKey_Enter, false) | key(ImGuiKey_KeypadEnter, false) | button(ImGuiKey_GamepadFaceDown, false))
      {
        activate = true;
      }
      if (key(ImGuiKey_Y, false) | button(ImGuiKey_GamepadFaceUp, false))
      {
        reset_now = true;
      }
      if (button(ImGuiKey_GamepadFaceRight, false))
      {
        BeginClose();
      }
      bool back = ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);
      if (key(ImGuiKey_Tab, false))
      {
        SetTab(tab + (back ? -1 : 1), now);
      }
      if (key(ImGuiKey_Q, false) | button(ImGuiKey_GamepadL1, false))
      {
        SetTab(tab - 1, now);
      }
      if (key(ImGuiKey_E, false) | button(ImGuiKey_GamepadR1, false))
      {
        SetTab(tab + 1, now);
      }
      for (int i = 0; i < kTabCount; ++i)
      {
        int digit = i + 1;
        if (key(ImGuiKey(ImGuiKey_0 + digit), false) || key(ImGuiKey(ImGuiKey_Keypad0 + digit), false))
        {
          SetTab(i, now);
        }
      }
      if (pad)
      {
        pad_input = true;
      }
      else if (keys)
      {
        pad_input = false;
      }
    }

    // The hints at the bottom right, right to left from `right`: the gamepad's buttons after the gamepad was used,
    // otherwise the keys. Clicking one does it.
    void Hints(ImDrawList *dl, float right, float cy, float a, bool live, double now)
    {
      float s = ui::Scale();
      struct Hint
      {
        const char *pad[2];
        const char *key;
        const char *label;
        int act; // 0 close, 1 next section, 2 reset, 3 select
      };
      std::vector<Hint> hints;
      hints.push_back({{"B", nullptr}, "ESC", L("BACK", "НАЗАД"), 0});
      if (can_reset)
      {
        hints.push_back({{"Y", nullptr}, "Y", L("STANDARD", "СТАНДАРТНЫЕ"), 2});
      }
      if (pad_input && RowsPage(tab, debug_page))
      {
        hints.push_back({{"A", nullptr}, nullptr, L("SELECT", "ВЫБРАТЬ"), 3});
      }
      hints.push_back({{"LB", "RB"}, "TAB", L("SECTION", "РАЗДЕЛ"), 1});
      float x = right;
      for (const Hint &h : hints)
      {
        if (!pad_input && !h.key)
        {
          continue;
        }
        ImVec2 ls = ui::SpacedSize(FontKind::kDisplaySmall, h.label, 0.08f);
        float gap = 9.0f * s;
        // Width first: the glyphs or the key, then the label (the game's order: button, then what it does).
        float lead = 0.0f;
        if (pad_input)
        {
          for (const char *g : h.pad)
          {
            if (g)
            {
              lead += (g[1] ? std::max(46.0f * s, ui::TextSize(FontKind::kDisplaySmall, g).x + 18.0f * s) : 26.0f * s) +
                      6.0f * s;
            }
          }
        }
        float key_w = 0.0f;
        if (!pad_input)
        {
          key_w = ui::SpacedSize(FontKind::kDisplaySmall, h.key, 0.05f).x + 14.0f * s;
        }
        float w = pad_input ? lead + gap + ls.x : ls.x + gap + key_w;
        float x0 = x - w;
        ImGui::PushID(h.act);
        ImGui::SetCursorScreenPos(ImVec2(x0, cy - 16.0f * s));
        bool click = ImGui::InvisibleButton("##hint", ImVec2(w, 32.0f * s)) && live;
        bool hovered = live && ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered)
        {
          ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        ImU32 col = ui::Fade(hovered ? ui::kWhite : ui::kPaper, a);
        if (pad_input)
        {
          float gx = x0;
          for (const char *g : h.pad)
          {
            if (g)
            {
              gx += PadGlyph(dl, gx, cy, g, a) + 6.0f * s;
            }
          }
          ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(x0 + lead + gap - 6.0f * s, cy - ls.y * 0.5f), col, h.label,
                     0.08f);
        }
        else
        {
          ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(x0, cy - ls.y * 0.5f), col, h.label, 0.08f);
          KeyFrame(dl, x0 + ls.x + gap, cy, h.key, a);
        }
        if (click)
        {
          switch (h.act)
          {
          case 0:
            BeginClose();
            break;
          case 1:
            SetTab(tab + 1, now);
            break;
          case 2:
            reset_now = true;
            break;
          default:
            activate = true;
            break;
          }
        }
        x = x0 - 30.0f * s;
      }
    }

    // UI thread, inside an ImGui frame; false once closed.
    bool Draw()
    {
      ImGuiIO &io = ImGui::GetIO();
      double now = ImGui::GetTime();
      if (opened < 0.0)
      {
        opened = now;
        tab_changed = now;
        fresh = true;
        if (ao2::invite::HasPendingInvite())
        {
          tab = kTabOnline; // its notice says the menu lists it
        }
      }
      float a = ui::EaseOutCubic(float(now - opened) / kOpenTime);
      if (closing >= 0.0)
      {
        float c = float(now - closing) / kCloseTime;
        if (c >= 1.0f)
        {
          return false;
        }
        a *= 1.0f - ui::EaseOutCubic(c);
      }
      bool live = closing < 0.0;
      float s = ui::Scale();
      const uint8_t *base = GuestBase();
      bool network = base && ao2::coop::InNetworkGame(base);

      const ImGuiViewport *vp = ImGui::GetMainViewport();
      ImGui::SetNextWindowPos(vp->Pos);
      ImGui::SetNextWindowSize(vp->Size);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
      ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32(0, 0, 0, 0));
      ImGui::Begin("Recomp Settings##debug_menu", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
      ImGui::PopStyleVar(2);
      if (live && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || g_close_requested.exchange(false)))
      {
        BeginClose();
      }
      ImDrawList *dl = ImGui::GetWindowDrawList();

      // The runtime passes Ctrl and Shift as keys but not as modifiers, so
      // text fields saw no Ctrl+V / Ctrl+C / Shift+arrows: given here (they
      // count from the next frame).
      {
        bool ctrl = ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl);
        bool shift = ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift);
        if (ctrl != ImGui::IsKeyDown(ImGuiMod_Ctrl))
        {
          io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
        }
        if (shift != ImGui::IsKeyDown(ImGuiMod_Shift))
        {
          io.AddKeyEvent(ImGuiMod_Shift, shift);
        }
      }
      if (live)
      {
        Keys(now);
      }

      const ImVec2 p0 = vp->Pos;
      const float W = vp->Size.x, H = vp->Size.y;

      // --- The game, darkened toward the left (the menu's side), ink in the corners ---
      {
        ImU32 c0 = ui::Fade(ui::kInk, 0.94f * a), c1 = ui::Fade(ui::kInk, 0.86f * a), c2 = ui::Fade(ui::kInk, 0.6f * a),
              c3 = ui::Fade(ui::kInk, 0.42f * a);
        float xa = p0.x + W * 0.46f, xb = p0.x + W * 0.72f, y1 = p0.y + H;
        dl->AddRectFilledMultiColor(p0, ImVec2(xa, y1), c0, c1, c1, c0);
        dl->AddRectFilledMultiColor(ImVec2(xa, p0.y), ImVec2(xb, y1), c1, c2, c2, c1);
        dl->AddRectFilledMultiColor(ImVec2(xb, p0.y), ImVec2(p0.x + W, y1), c2, c3, c3, c2);
        ImU32 none = ui::Fade(ui::kInk, 0.0f), low = ui::Fade(ui::kInk, 0.55f * a);
        dl->AddRectFilledMultiColor(ImVec2(p0.x, y1 - H * 0.24f), ImVec2(p0.x + W, y1), none, none, low, low);
        InkSplatter(dl, p0, vp->Size, a, 1337);
      }

      // Badges: the achievements unlocked, an invite waiting, the cheats on.
      if (now >= badges_time)
      {
        badges_time = now + 1.0;
        ao2::ach::Progress(ach_got, ach_total);
      }
      int cheats_on = 0;
      for (bool on : {bool(REXCVAR_GET(ao2_god_mode)), bool(REXCVAR_GET(ao2_god_partner)),
                      bool(REXCVAR_GET(ao2_infinite_ammo)), std::fabs(REXCVAR_GET(ao2_game_speed) - 1.0) > 0.001})
      {
        cheats_on += on ? 1 : 0;
      }

      const float left = p0.x + std::min(70.0f * s, W * 0.038f);
      const float right = p0.x + W - (left - p0.x);
      const float list_w = std::min(337.0f * s, W * 0.31f);
      const float sheet_x = left + list_w + 38.0f * s;
      const float header_y = p0.y + 55.0f * s;
      const float foot_cy = p0.y + H - 40.0f * s;
      Stamp(dl, ImVec2(left, header_y), list_w - 10.0f * s, "Recomp Settings", -3.0f, a);

      const float separator_y = header_y + 64.0f * s;
      dl->AddLine(ImVec2(sheet_x, separator_y), ImVec2(right, separator_y), ui::Fade(ui::kPaper, 0.18f * a));
      dl->AddRectFilled(ImVec2(sheet_x, separator_y - s), ImVec2(sheet_x + 50.0f * s, separator_y + s),
                        ui::Fade(ui::kBlood, a));

      // The three groups share one navigation order for mouse, keyboard and gamepad.
      {
        float y = header_y + 94.0f * s;
        const float caption_step = 28.0f * s, group_gap = 13.0f * s;
        const float item_h = std::clamp((foot_cy - y - 3.0f * caption_step - 2.0f * group_gap - 16.0f * s) /
                                            float(kTabCount) - 3.0f * s,
                                        23.0f * s, 45.0f * s);
        for (int i = 0; i < kTabCount; ++i)
        {
          if (const char *group = NavigationGroup(i))
          {
            y += i == 0 ? 0.0f : group_gap;
            ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(left + 14.0f * s, y), ui::Fade(ui::kEmber, a), group, 0.10f);
            y += caption_step;
          }
          float in = ui::EaseOutCubic(ui::Clamp01(float(now - opened - 0.04 * i) / 0.4f));
          float ia = a * in, ox = -(1.0f - in) * 24.0f * s;
          ImVec2 mn(left + ox, y), mx(left + ox + list_w, y + item_h);
          ImGui::PushID(1000 + i);
          ImGui::SetCursorScreenPos(mn);
          if (ImGui::InvisibleButton("##section", ImVec2(list_w, item_h)) && live)
          {
            SetTab(i, now);
          }
          bool hovered = live && ImGui::IsItemHovered();
          ImGui::PopID();
          if (hovered)
          {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
          }
          bool on = i == tab;
          std::string hid = "section_on" + std::to_string(i);
          float h = Eased(hid.c_str(), on, 16.0f);
          float shift = 11.0f * s * h, cy = y + item_h * 0.5f;
          if (hovered && !on)
          {
            SkewQuad(dl, ImVec2(mn.x + 8.0f * s, mn.y), mx, ui::Fade(ui::kPaper, 0.10f * ia),
                     ui::Fade(ui::kPaper, 0.02f));
          }
          if (h > 0.01f)
          {
            float split = mn.x + shift + list_w * 0.7f;
            ImVec2 pm(mn.x + shift + 8.0f * s, mn.y + 4.0f * s), px(mx.x + shift, mx.y - 4.0f * s);
            SkewQuad(dl, pm, ImVec2(split, px.y), ui::Fade(ui::kBlood, 0.9f * h * ia),
                     ui::Fade(ui::kBlood, 0.55f * h * ia));
            SkewQuad(dl, ImVec2(split, pm.y), px, ui::Fade(ui::kBlood, 0.55f * h * ia),
                     ui::Fade(ui::kBlood, 0.0f));
            ImVec2 dc(mn.x + shift + 30.0f * s, cy);
            dl->AddCircleFilled(dc, 9.0f * s, ui::Fade(ui::kWhite, 0.18f * h * ia), 16);
            dl->AddCircleFilled(dc, 4.5f * s, ui::Fade(ui::kWhite, h * ia), 16);
          }
          const char *name = L(kTabNames[i].english, kTabNames[i].russian);
          ImVec2 ts = ui::SpacedSize(FontKind::kDisplaySmall, name, 0.07f);
          ImU32 col = on ? ui::kWhite : (hovered ? ui::kPaper : ui::kDust);
          ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(mn.x + shift + 44.0f * s, cy - ts.y * 0.5f),
                     ui::Fade(col, ia), name, 0.07f);
          // Its badge at the right.
          std::string badge;
          ImU32 badge_col = kBadgeGold;
          if (i == kTabDebug && cheats_on > 0)
          {
            badge = std::to_string(cheats_on);
            badge_col = ui::kGreen;
          }
          else if (i == kTabAchievements && ach_total > 0)
          {
            badge = std::to_string(ach_got) + "/" + std::to_string(ach_total);
          }
          if (!badge.empty())
          {
            ImVec2 bs = ui::TextSize(FontKind::kDisplaySmall, badge.c_str());
            ui::Text(dl, FontKind::kDisplaySmall, ImVec2(mx.x - 16.0f * s - bs.x, cy - bs.y * 0.5f),
                     ui::Fade(on ? ui::kWhite : badge_col, ia), badge.c_str());
          }
          if (i == kTabOnline && ao2::invite::HasPendingInvite())
          {
            float pulse = 0.5f + 0.5f * std::sin(float(now) * 4.0f);
            ImVec2 dc(mx.x - 20.0f * s, cy);
            ImU32 dcol = on ? ui::kWhite : ui::kGreen;
            dl->AddCircleFilled(dc, 4.0f * s, ui::Fade(dcol, ia));
            dl->AddCircle(dc, (4.0f + 5.0f * pulse) * s, ui::Fade(dcol, (1.0f - pulse) * ia), 16, 1.0f * s);
          }
          y += item_h + 3.0f * s;
        }
      }
      const char *page = L(kTabNames[tab].english, kTabNames[tab].russian);
      ui::Spaced(dl, FontKind::kTitle, ImVec2(sheet_x, header_y + 9.0f * s), ui::Fade(ui::kPaper, a), page, 0.06f);

      // --- At the bottom: where the game is (left), the hints (right) ---
      {
        const char *status = network ? L("ONLINE CO-OP", "ОНЛАЙН-КООП") : L("LOCAL SESSION", "ЛОКАЛЬНАЯ СЕССИЯ");
        ImVec2 ss = ui::SpacedSize(FontKind::kDisplaySmall, status, 0.2f);
        dl->AddCircleFilled(ImVec2(left + 4.0f * s, foot_cy), 4.0f * s,
                            ui::Fade(network ? ui::kGreen : ui::kEmber, a));
        ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(left + 18.0f * s, foot_cy - ss.y * 0.5f),
                   ui::Fade(ui::kPaper, 0.55f * a), status, 0.2f);
      }

      // --- The sheet: the section's rows (or its list), sliding in from the side it was picked on; the selected
      // row's note at the right ---
      float t = ui::EaseOutCubic(float(now - tab_changed) / 0.3f);
      float ca = a * ui::Clamp01(float(now - tab_changed) / 0.18f);
      content_alpha = ca;
      float shift = (1.0f - t) * 24.0f * s * float(tab_dir);
      const float panel_y = separator_y + 20.0f * s;
      const float help_bottom = foot_cy - 30.0f * s;
      float sheet_w = right - sheet_x;
      ui::FieldPanel(dl, ImVec2(sheet_x - 12.0f * s, panel_y - 9.0f * s),
                     ImVec2(right + 10.0f * s, help_bottom + 6.0f * s), a);
      const float sheet_y0 = tab == kTabDebug ? DebugTabs(ImVec2(sheet_x, panel_y), sheet_w, ca, live) : panel_y;
      const bool rows = RowsPage(tab, debug_page);
      const bool side_note = rows && sheet_w >= 1040.0f * s;
      const float note_w = std::min(390.0f * s, sheet_w * 0.32f);
      const float sheet_y1 = help_bottom - (rows && !side_note ? 86.0f * s : 0.0f);
      if (side_note)
      {
        sheet_w -= note_w + 34.0f * s;
      }
      ImVec2 cmn(sheet_x + shift, sheet_y0), cmx(sheet_x + sheet_w + shift, sheet_y1);
      dl->PushClipRect(ImVec2(sheet_x - 24.0f * s, sheet_y0 - 4.0f * s), ImVec2(cmx.x + 24.0f * s, sheet_y1 + 4.0f * s),
                       true);
      rows_seen = 0;
      can_reset = false;
      note_title = note_body = note_meta = nullptr;
      switch (tab)
      {
      case kTabDisplay:
        Scrolling("display", cmn, cmx, [&](ImVec2 o, float w) { return DrawDisplay(o, w, ca, live); });
        break;
      case kTabGraphics:
        Scrolling("graphics", cmn, cmx, [&](ImVec2 o, float w) { return DrawGraphics(o, w, ca, live); });
        break;
      case kTabSound:
        Scrolling("sound", cmn, cmx, [&](ImVec2 o, float w) { return DrawSound(o, w, ca, live); });
        break;
      case kTabControls:
        Scrolling("controls", cmn, cmx, [&](ImVec2 o, float w) { return DrawControls(o, w, ca, live); });
        break;
      case kTabGame:
        Scrolling("game", cmn, cmx, [&](ImVec2 o, float w) { return DrawGame(o, w, ca, live); });
        break;
      case kTabOnline:
        Themed("online", cmn, cmx, ca, [&] { Coop(base, network); });
        break;
      case kTabDebug:
        switch (debug_page)
        {
        case kDebugDiagnostics:
          Scrolling("debug_diagnostics", cmn, cmx, [&](ImVec2 o, float w) { return DrawDiagnostics(o, w, ca, live, base); });
          break;
        case kDebugCheats:
          Scrolling("debug_cheats", cmn, cmx, [&](ImVec2 o, float w) { return DrawCheats(o, w, ca, live, network); });
          break;
        case kDebugCheckpoints:
          Themed("debug_checkpoints", cmn, cmx, ca, [&] { Missions(network); });
          break;
        case kDebugNetwork:
          Themed("debug_network", cmn, cmx, ca, [&] { NetworkDebug(base, network); });
          break;
        case kDebugConsole:
          Themed("debug_console", cmn, cmx, ca, [&] { Console(network); });
          break;
        }
        break;
      default:
        ao2::ach::DrawTab(cmn, cmx, fresh, ca);
        break;
      }
      dl->PopClipRect();
      rows_last = rows_seen;
      if (rows_last > 0 && sel >= rows_last)
      {
        sel = rows_last - 1;
      }
      reset_now = false; // Y on a page without standard settings does nothing
      step = 0;          // the keys' asks were the rows' (a click on a hint below asks for the next frame)
      activate = false;
      keys_moved = false;
      fresh = false;

      if (rows && note_title && side_note)
      {
        FieldNote(dl, ImVec2(right - note_w + shift * 0.5f, sheet_y0 + 34.0f * s), note_w, note_title, note_body,
                  note_meta, ca);
      }
      else if (rows && note_body && *note_body)
      {
        const float y = sheet_y1 + 10.0f * s;
        dl->AddLine(ImVec2(sheet_x, y), ImVec2(right, y), ui::Fade(ui::kEmber, 0.45f * ca));
        dl->PushClipRect(ImVec2(sheet_x, y), ImVec2(right, help_bottom), true);
        Wrapped(dl, FontKind::kBody, ImVec2(sheet_x, y + 9.0f * s), sheet_w, ui::Fade(ui::kPaper, ca), note_body);
        dl->PopClipRect();
      }
      Hints(dl, right, foot_cy, a, live, now);

      ImGui::End();
      ImGui::PopStyleColor();
      return true;
    }
  };

#undef AO2_TOGGLE_ROW
#undef AO2_SLIDER_ROW

  Menu g_menu; // UI thread (the window's draw); kept between openings
} // namespace

namespace ao2::debug
{
  void SetGameDataRoot(const std::filesystem::path &root)
  {
    g_data_root = root;
  }

  void Toggle()
  {
    if (g_open.load())
    {
      g_close_requested = true;
      return;
    }
    g_open = true;
    g_close_requested = false;
    ao2::menu::OpenWindow(
        "debug",
        []() {
          if (g_menu.opened < 0.0)
          {
            g_menu.closing = -1.0;
          }
          bool open = g_menu.Draw();
          if (!open)
          {
            g_menu.opened = -1.0;
            g_menu.closing = -1.0;
            g_open = false;
          }
          return open;
        },
        /*own_escape=*/true);
  }

  void GameThreadTick(PPCContext &, uint8_t *base)
  {
    uint32_t controller = LocalController(base);
    if (controller && !ao2::ue3::IsLive(base, controller))
    {
      controller = 0;
    }
    ApplyGameSpeed(base, controller);
    if (g_open.load(std::memory_order_relaxed))
    {
      // A few times a second is enough for the menu.
      static uint32_t frame = 0;
      if (++frame % 10 == 0)
      {
        TakeSnapshot(base, controller);
      }
    }
  }
} // namespace ao2::debug
