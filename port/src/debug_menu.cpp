//
// A port window (perf_host.h OpenWindow: modal, the game gets no input while
//
// - Co-op: the session as the port sees it (players, lockstep frame, the
//   travels), the players window, the partner's character teleported to this
//   player's (coop_teleport.cpp), and ao2_coop_start_checkpoint (both players
//   game's own names (CheckpointName_<name> in Localization\Coalesced.int; the
//   in-between ones, e.g. 01_011, have none). A double-click or Load runs the
//   console's "checkpoint <name>" (console_cmd.cpp); a filter; the last loads.
//   Single player only: in online co-op a load on one machine desyncs the
//   lockstep. The loaded checkpoint becomes the profile's current one when the
//   game saves.
//   answers.
//
// F1 (ao2_debug_menu_key) opens and closes it, as Esc does.
#include "debug_menu.h"

#include "coop.h"
#include "coop_invite.h"
#include "console_cmd.h"
#include "guest_call.h"
#include "perf_host.h"
#include "perf_overlay.h"
#include "ue3_reflect.h"
#include "ui_theme.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/runtime.h>

REXCVAR_DEFINE_STRING(ao2_debug_menu_key, "F1", "Debug",
REXCVAR_DEFINE_DOUBLE(ao2_game_speed, 1.0, "Cheats",
                      "Debug: game speed (WorldInfo.TimeDilation, as UE3's slomo), single player only; 1 = normal")
    .range(0.05, 8.0);

REXCVAR_DECLARE(bool, ao2_god_mode);
REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DECLARE(int32_t, ao2_fps_target);
REXCVAR_DECLARE(double, ao2_native_gpu_resolution_scale);
REXCVAR_DECLARE(bool, ao2_decouple);
REXCVAR_DECLARE(int32_t, ao2_sim_hz);
REXCVAR_DECLARE(bool, ao2_interp_camera);
REXCVAR_DECLARE(bool, ao2_interp_objects);
REXCVAR_DECLARE(bool, ao2_predict_camera);
REXCVAR_DECLARE(bool, ao2_decouple_world_time);
REXCVAR_DECLARE(bool, ao2_skip_cutscenes);
REXCVAR_DECLARE(bool, ao2_skip_unskippable);
REXCVAR_DECLARE(bool, ao2_auto_skip_cutscenes);
REXCVAR_DECLARE(double, ao2_mouse_sensitivity);
REXCVAR_DECLARE(bool, ao2_mouse_dash_smooth);
REXCVAR_DECLARE(std::string, ao2_coop_start_checkpoint);
REXCVAR_DECLARE(std::string, ao2_fps_overlay_key);
REXCVAR_DECLARE(std::string, ao2_players_key);
REXCVAR_DECLARE(std::string, ao2_invite_accept_key);

namespace
{
  namespace ui = ao2::ui;
  using ui::FontKind;
  using namespace ao2::guest;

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
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(g_data_root / "AO3Game" / "Checkpoints", ec))
    {
      std::string id = entry.path().filename().string();
      if (!entry.is_regular_file(ec) || id.size() < 5 || id[2] != '_' ||
          !std::all_of(id.begin(), id.end(), [](char c) { return std::isdigit(uint8_t(c)) || c == '_'; }))
      {
        continue;
      }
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
    }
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
  // ---------------------------------------------------------------------------

  const uint8_t *GuestBase()
  {
    auto *runtime = rex::Runtime::instance();
    return runtime ? runtime->virtual_membase() : nullptr;
  }

    dl->AddPolyline(pts, 3, col, ImDrawFlags_None, thickness);
  }

  int g_theme_colors = 0;

  void PushTheme(float alpha)
  {
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    const std::pair<ImGuiCol, ImU32> colors[] = {
        {ImGuiCol_PopupBg, ui::kPanel},
    };
    for (const auto &[col, value] : colors)
    {
      ImGui::PushStyleColor(col, value);
    }
    g_theme_colors = IM_ARRAYSIZE(colors);
  }

  void PopTheme()
  {
    ImGui::PopStyleColor(g_theme_colors);
  }

  {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float right = pos.x + ImGui::GetContentRegionAvail().x;
  }

  void Hint(const char *text)
  {
    ImGui::PushStyleColor(ImGuiCol_Text, ui::kMuted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
  }

  struct Menu
  {
    std::vector<Chapter> chapters;
    bool scanned = false;
    std::string selected;
    char filter[32] = {};
    std::vector<std::string> recent; // newest first
    char command[256] = {};
    int history_seen = 0;
    char coop_checkpoint[16] = {};
    double opened = -1.0;
    double closing = -1.0;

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

    {
      {
      }
    {
      }
    {
    {
    {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      }
    }
    }

    {
      ImDrawList *dl = ImGui::GetWindowDrawList();
        {
        }
      {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      {
      }
      {
      }
      {
    {
      }
    {
      ImDrawList *dl = ImGui::GetWindowDrawList();
    {
      ImDrawList *dl = ImGui::GetWindowDrawList();
    }
    {
    }
    {
    }
        ImDrawList *dl = ImGui::GetWindowDrawList();
        {
        }
        }
      }
      }
      ImGui::EndChild();

    {
      {
        int mode = ao2::perf::GetMode();
      bool decouple = REXCVAR_GET(ao2_decouple);
    {
        {
    }
      {
    }

    {
      bool skip = REXCVAR_GET(ao2_skip_cutscenes);
        }
        {
        {
        {
        }
        }

      Snapshot snap;
      {
        std::lock_guard lock(g_snapshot_mutex);
        snap = g_snapshot;
      }
      if (!snap.valid)
      {
      }
      char text[128];
      if (snap.has_pawn)
      {
        std::snprintf(text, sizeof(text), "%d / %d", snap.health, snap.health_max);
        std::snprintf(text, sizeof(text), "%.0f  %.0f  %.0f", snap.x, snap.y, snap.z);
      }
      else
      {
      }
      std::snprintf(text, sizeof(text), "x%.2f", snap.time_dilation);
      {
        std::snprintf(text, sizeof(text), "%.1f %.1f %.1f", snap.x, snap.y, snap.z);
        ImGui::SetClipboardText(text);
      }
    }

    void Missions(bool network)
    {
      {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::kRed);
      }
      ImGui::SameLine();
      {
      }
      {
        for (const std::string &id : recent)
        {
          ImGui::SameLine();
          ImGui::PushID(id.c_str());
          ImGui::BeginDisabled(network);
          if (ImGui::SmallButton(id.c_str()))
          {
          }
          ImGui::EndDisabled();
          ImGui::PopID();
        }
      }

      std::string needle = filter;
      std::transform(needle.begin(), needle.end(), needle.begin(), [](char c) { return char(std::tolower(uint8_t(c))); });
      if (ImGui::BeginChild("checkpoints", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders))
      {
        if (chapters.empty())
        {
        }
        for (const Chapter &chapter : chapters)
        {
          int shown = 0;
          for (const Checkpoint &cp : chapter.checkpoints)
          {
            shown += Matches(cp, needle);
          }
          {
          }
          std::string header = ChapterTitle(chapter) + "##" + chapter.prefix;
          if (!needle.empty())
          {
            ImGui::SetNextItemOpen(true);
          }
          if (!ImGui::CollapsingHeader(header.c_str()))
          {
          }
          for (const Checkpoint &cp : chapter.checkpoints)
          {
            if (!Matches(cp, needle))
            {
            }
            ImGui::PushID(cp.id.c_str());
            bool minor = cp.title.empty();
            if (minor)
              ImGui::PushStyleColor(ImGuiCol_Text, ui::kMuted);
            if (ImGui::Selectable(Label(cp).c_str(), selected == cp.id, ImGuiSelectableFlags_AllowDoubleClick))
              selected = cp.id;
              load = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            }
      ImGui::BeginDisabled(selected.empty() || network);
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (const Checkpoint *cp = selected.empty() ? nullptr : Find(selected))
      {
        ImGui::TextDisabled("%s", Label(*cp).c_str());
      }
      if (load && !selected.empty() && !network)
      {
        Load(selected);
        BeginClose();
      }
    }

    void Coop(const uint8_t *base, bool network)
    {
      uint32_t players = base ? ao2::coop::SessionPlayers(base) : 0;
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(network ? ui::kGreen : ui::kMuted), "%s", state);
      std::string players_key = REXCVAR_GET(ao2_players_key);
      if (ImGui::Button(open_label.c_str()))
      {
        BeginClose();
        ao2::invite::ShowPlayers();
      }
      ImGui::SameLine();
      {
        ao2::invite::InviteAll();
      }

      ImGui::BeginDisabled(!network);
      {
        ao2::coop::RequestTeleport();
        BeginClose();
      }
      ImGui::SameLine();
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

      std::string current = REXCVAR_GET(ao2_coop_start_checkpoint);
      if (!ImGui::IsAnyItemActive() || coop_checkpoint[0] == 0)
      {
        std::snprintf(coop_checkpoint, sizeof(coop_checkpoint), "%s", current.c_str());
      }
      if (ImGui::InputTextWithHint("##coopcp", "05_00", coop_checkpoint, sizeof(coop_checkpoint)))
      {
        REXCVAR_SET(ao2_coop_start_checkpoint, std::string(coop_checkpoint));
      }
      ImGui::SameLine();
      ImGui::BeginDisabled(selected.empty());
      if (ImGui::Button(use.c_str()))
      {
        REXCVAR_SET(ao2_coop_start_checkpoint, selected);
        std::snprintf(coop_checkpoint, sizeof(coop_checkpoint), "%s", selected.c_str());
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      {
        REXCVAR_SET(ao2_coop_start_checkpoint, std::string());
        coop_checkpoint[0] = 0;
      }

      std::vector<std::string> travels = ao2::console::Travels();
      if (travels.empty())
      {
      }
      for (auto it = travels.rbegin(); it != travels.rend() && it - travels.rbegin() < 5; ++it)
      {
        ImGui::TextDisabled("%s", it->c_str());
      }
    }

    void Console(bool network)
    {
      std::vector<ao2::console::Entry> history = ao2::console::History();
      if (ImGui::BeginChild("history", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders))
      {
        if (history.empty())
        {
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
      ImGui::BeginDisabled(network);
                                            ImGuiInputTextFlags_EnterReturnsTrue);
      ImGui::SameLine();
      ImGui::EndDisabled();
      if ((enter || run) && command[0] && !network)
      {
        ao2::console::Queue(command);
        command[0] = 0;
      }
      if (network)
      {
      }
    }

    {
      {
          }
        }

    // UI thread, inside an ImGui frame; false once closed.
    bool Draw()
    {
      double now = ImGui::GetTime();
      if (opened < 0.0)
      {
        opened = now;
      }
      if (!scanned)
      {
        chapters = ScanCheckpoints();
        scanned = true;
      }
      if (closing >= 0.0)
      {
        if (c >= 1.0f)
        {
          return false;
        }
        a *= 1.0f - ui::EaseOutCubic(c);
      }
      const uint8_t *base = GuestBase();
      bool network = base && ao2::coop::InNetworkGame(base);

      const ImGuiViewport *vp = ImGui::GetMainViewport();
      ImGui::Begin("##debug_menu", nullptr,
      {
        BeginClose();
      }
      ImDrawList *dl = ImGui::GetWindowDrawList();
      {
        }

      {
      {
      }
      {
      }
      {
          }
        }

        auto key = [&](const std::string &k, const char *text) {
          {
          }
        };
        key(REXCVAR_GET(ao2_fps_overlay_key), "FPS");

      ImGui::End();
      return true;
    }
  };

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
