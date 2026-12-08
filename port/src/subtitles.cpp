// subtitles.cpp - Subtitles for the voice lines.
//
// The game has none: its menu's "Subtitles" setting is commented out in
// Coalesced.int and there is no text for the voice. The text is ours
// (tools\subs: every .wem of SoundBank\Xenon\English(US) decoded, transcribed
// by Whisper and proofread; then translated), in subtitles\<language>.tsv.
//
// Which line plays: every Wwise source the sound engine starts parses its
// media's RIFX header (sub_8313EA18, r3 = data, r4 = size; its eight callers
// are the source types - bank and streamed, PCM, XMA, Vorbis). A line is
// known by its start: FNV-1a 64 of its first 4096 bytes (fewer when the
// whole .wem is shorter, RIFX size + 8) - the tools compute the same key
// from the extracted .wem. Sound effects, music and the other languages'
// lines are simply not in the table.
//
// A subtitle stays for the line's length (from the table) plus a moment; up
// to three are stacked, the newest at the bottom. A long line (a radio
// broadcast) is shown in timed parts.
//
// Full-screen Bink movies (the intro, the chapter intros, the morality
// comics) have their voice in the movie: those rows are timed segments of a
// movie. The player opens a movie in sub_82BF1E60 (r3 = player, r5 = the
// movie's name, an 8-bit string: "00_Intro_Final", "LoadingCoin.bik"; it
// also reads the movie's .txt of subtitle timings, which no movie of this
// game has any text for); its Bink handle is at player +88 (+12 current
// frame, 1-based; +20 / +24 frame rate). A segment shows while the movie's
// time is inside it.
//
// Drawn by the frame rate overlay's ImGui layer (perf_host.cpp), centred
// in the lower part of the picture, above the HUD's prompts and the menus'
// help bar. No band behind the text: the face is Bahnschrift, the one closest
// to the game's own type (ue3_fonts.cpp draws its Cyrillic in it), warm white
// with a dark outline and a soft drop shadow, as the HUD's text has.
#include "subtitles.h"

#include "cutscene_skip.h"
#include "menu_mouse.h"
#include "ui_theme.h"
#include "utils.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <chrono>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_subtitles, true, "Gameplay", "Subtitles for the voice lines");
REXCVAR_DEFINE_STRING(ao2_subtitles_language, "auto", "Gameplay",
                      "Subtitles' language: auto (Russian when Windows is in Russian), en, ru");
REXCVAR_DEFINE_DOUBLE(ao2_subtitles_scale, 1.0, "Gameplay", "Subtitles' text size (1 = 34 px at 1080 lines)");
REXCVAR_DEFINE_BOOL(ao2_subtitles_log, false, "Debug",
                    "Log every voice source the sound engine starts, with its key (tools\\subs)");

namespace
{
  using Clock = std::chrono::steady_clock;

  constexpr uint32_t kKeyBytes = 4096;
  constexpr size_t kShown = 3;
  constexpr float kBaseSize = 34.0f;
  constexpr float kBottom = 0.86f; // the newest line's bottom, of the picture's height
  constexpr float kFade = 0.15f;  // s
  constexpr float kLinger = 0.6f; // s after the line

  // A long line comes in parts: "[0]First sentence. [4.2]Second sentence."
  // (seconds from the line's start).
  struct Line
  {
    float seconds = 0.0f;
    bool radio = false;
    std::vector<std::pair<float, std::string>> parts; // by start
  };

  std::vector<std::pair<float, std::string>> Parts(const std::string &text)
  {
    std::vector<std::pair<float, std::string>> parts;
    size_t p = 0;
    float at = 0.0f;
    while (p < text.size())
    {
      if (text[p] == '[')
      {
        size_t close = text.find(']', p);
        char *end = nullptr;
        float t = close == std::string::npos ? 0.0f : std::strtof(text.c_str() + p + 1, &end);
        if (close != std::string::npos && end == text.c_str() + close)
        {
          at = t;
          p = close + 1;
          continue;
        }
      }
      size_t next = text.find('[', p + 1);
      std::string piece = text.substr(p, next == std::string::npos ? std::string::npos : next - p);
      while (!piece.empty() && piece.back() == ' ')
      {
        piece.pop_back();
      }
      if (!piece.empty())
      {
        parts.emplace_back(at, std::move(piece));
      }
      p = next == std::string::npos ? text.size() : next;
    }
    return parts;
  }

  struct Shown
  {
    const Line *line = nullptr;
    Clock::time_point start, end;
    bool enemy = false;
    bool radio_menu = false;
    bool story = false;
  };

  struct MovieLine
  {
    float start = 0.0f, end = 0.0f; // s
    std::string text;
  };

  std::mutex g_mutex;
  std::unordered_map<uint64_t, Line> g_lines; // g_mutex
  std::string g_language;                     // g_mutex: the table's ("" = not loaded)
  std::deque<Shown> g_shown;                  // g_mutex
  Clock::time_point g_next_chopper_line;      // g_mutex
  std::atomic<bool> g_active{false};

  std::unordered_map<std::string, std::vector<MovieLine>> g_movies; // g_mutex, by lower-case name
  const std::vector<MovieLine> *g_movie = nullptr;                  // g_mutex: the open movie's
  std::atomic<uint32_t> g_player{0}; // the movie player that has it
  std::atomic<const uint8_t *> g_base{nullptr};

  ImFont *g_font = nullptr; // UI thread

  // A guest address in host memory: the physical range (0xE0000000 and up,
  // where the sound banks' media are) sits 4 KB further, as in the
  // recompiled code's loads (REX_PHYS_HOST_OFFSET).
  const uint8_t *Host(const uint8_t *base, uint32_t address)
  {
    return base + address + (address >= 0xE0000000u ? 0x1000u : 0u);
  }

  uint32_t Load32(const uint8_t *base, uint32_t address)
  {
    uint32_t v;
    std::memcpy(&v, Host(base, address), 4);
    return std::byteswap(v);
  }

  uint64_t Key(const uint8_t *data, uint32_t size)
  {
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t i = 0; i < size; ++i)
    {
      h = (h ^ data[i]) * 0x100000001B3ull;
    }
    return h;
  }

  std::string Lower(std::string s)
  {
    for (char &c : s)
    {
      c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
  }

  std::string Language()
  {
    std::string_view lang = ao2::subs::LanguageSetting();
    if (lang != "auto")
    {
      return std::string(lang);
    }
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN ? "ru" : "en";
  }

  // g_mutex held: subtitles\<language>.tsv next to the exe, else in the
  // repository's port folder. Lines: wem id TAB key (16 hex digits) TAB
  // seconds TAB text; '#' comments (tools\subs\table.py fills key and seconds).
  void LoadTable(const std::string &language)
  {
    namespace fs = std::filesystem;
    g_language = language;
    g_lines.clear();
    g_shown.clear();
    g_movies.clear();
    g_movie = nullptr;
    g_player = 0;
    std::string name = g_language + ".tsv";
    fs::path path;
    for (const fs::path &dir : {rex::filesystem::GetExecutableFolder() / "subtitles", utils::RepoRoot() / "subtitles"})
    {
      std::error_code ec;
      if (fs::exists(dir / name, ec))
      {
        path = dir / name;
        break;
      }
    }
    if (path.empty())
    {
      REXLOG_WARN("subtitles: no subtitles\\{}", name);
      return;
    }
    std::ifstream in(path, std::ios::binary);
    std::string row;
    while (std::getline(in, row))
    {
      if (!row.empty() && row.back() == '\r')
      {
        row.pop_back();
      }
      if (row.empty() || row[0] == '#')
      {
        continue;
      }
      size_t a = row.find('\t');
      size_t b = a == std::string::npos ? a : row.find('\t', a + 1);
      size_t c = b == std::string::npos ? b : row.find('\t', b + 1);
      if (c == std::string::npos || c + 1 >= row.size())
      {
        continue;
      }
      std::string first = row.substr(0, a);
      if (first.size() > 4 && first.ends_with(".bik"))
      {
        // A movie's segment: name.bik TAB start TAB end TAB text.
        MovieLine line;
        line.start = std::strtof(row.c_str() + a + 1, nullptr);
        line.end = std::strtof(row.c_str() + b + 1, nullptr);
        line.text = row.substr(c + 1);
        g_movies[Lower(first.substr(0, first.size() - 4))].push_back(std::move(line));
        continue;
      }
      Line line;
      line.seconds = std::strtof(row.c_str() + b + 1, nullptr);
      std::string text = row.substr(c + 1);
      line.radio = text.starts_with("[radio]");
      if (line.radio)
        text.erase(0, 7);
      line.parts = Parts(text);
      // Some banks encode the same line differently. Accept alternate
      // media hashes in the key column, separated by '|'.
      size_t start = a + 1;
      for (size_t separator = row.find('|', start); separator < b; separator = row.find('|', start))
      {
        g_lines[std::strtoull(row.c_str() + start, nullptr, 16)] = line;
        start = separator + 1;
      }
      g_lines[std::strtoull(row.c_str() + start, nullptr, 16)] = std::move(line);
    }
    REXLOG_INFO("subtitles: {} lines, {} movies from {}", g_lines.size(), g_movies.size(), rex::path_to_utf8(path));
  }

  // g_mutex held: the table of the language now chosen.
  void SyncTable()
  {
    std::string language = Language();
    if (language != g_language)
    {
      LoadTable(language); // also when the language changes
    }
  }

  // The open movie's time in seconds; negative when none plays.
  float MovieTime()
  {
    const uint8_t *base = g_base.load(std::memory_order_relaxed);
    uint32_t player = g_player.load(std::memory_order_relaxed);
    uint32_t bink = base && player ? Load32(base, player + 88) : 0;
    if (!bink)
    {
      return -1.0f;
    }
    uint32_t frame = Load32(base, bink + 12), rate = Load32(base, bink + 20), div = Load32(base, bink + 24);
    if (!rate || !div || !frame)
    {
      return -1.0f;
    }
    return float(double(frame - 1) * div / rate);
  }

  bool EmbassyEnemyLine(uint64_t key)
  {
    // Enemy chatter captured around the helicopter crash, plus the
    // looping surrender warnings from the embassy loudspeakers.
    switch (key)
    {
    case 0xfaae5f864478d6bbull:
    case 0x68d0b624a8066c4dull:
    case 0xa9ea8234f15a1eacull:
    case 0xa40dd504a4a4c854ull:
    case 0x797089c82283437dull:
    case 0xcb4d5dfe211fe659ull:
    case 0x9954f51f793f0823ull:
    case 0xea52baa2ef81a013ull:
    case 0x9a9d970690b165a7ull:
      return true;
    default:
      return false;
    }
  }

  // Sound engine thread: a source's media is being parsed.
  void OnMedia(const uint8_t *base, uint32_t data, uint32_t size)
  {
    if (!data || size < 12 || Load32(base, data) != 0x52494658) // RIFX
    {
      return;
    }
    uint32_t n = std::min({Load32(base, data + 4) + 8, kKeyBytes, size});
    uint64_t key = Key(Host(base, data), n);
    std::lock_guard lock(g_mutex);
    SyncTable();
    auto it = g_lines.find(key);
    if (REXCVAR_GET(ao2_subtitles_log))
    {
      REXLOG_INFO("subtitles: source {:016x} ({} bytes){}{}", key, size, it == g_lines.end() ? "" : ": ",
                  it == g_lines.end() || it->second.parts.empty() ? "" : it->second.parts[0].second);
    }
    if (it == g_lines.end())
    {
      return;
    }
    Clock::time_point now = Clock::now();
    const bool enemy = EmbassyEnemyLine(key);
    if (enemy && ao2::skip::DirectedMatineePlaying())
      return;
    // The looping embassy loudspeakers can start all three warnings at once.
    // Keep an occasional warning in gameplay without stacking or extending it.
    const bool chopper_warning =
        key == 0x9954f51f793f0823ull || key == 0xea52baa2ef81a013ull || key == 0x9a9d970690b165a7ull;
    if (chopper_warning)
    {
      if (now < g_next_chopper_line)
        return;
      g_next_chopper_line = now + std::chrono::seconds(30);
    }
    auto length = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<float>(std::max(it->second.seconds, 1.0f) + kLinger));
    const bool radio_menu = it->second.radio && ao2::menumouse::TopScreen().ends_with(".G06_Collectables");
    const bool story = key == 0x806f464e62eed553ull || // "Quiet. Hostiles ahead."
                       key == 0x1ef0c06734aaea8full || key == 0x64b57d8562d92a3aull ||
                       key == 0x2f2069d17679be76ull || key == 0x4b301bfcac966820ull || key == 0x96273a71842ae5fcull;
    if (enemy && std::any_of(g_shown.begin(), g_shown.end(), [&](const Shown &s) { return s.story && s.end > now; }))
      return;
    std::erase_if(g_shown, [&](const Shown &s) {
      return s.end <= now || (radio_menu && s.radio_menu) || (story && s.enemy);
    });
    // Keep an active line on screen when it retriggers. A radio replay
    // in the collectables menu starts again at the first timed part.
    for (Shown &s : g_shown)
    {
      if (s.line == &it->second && s.radio_menu == radio_menu)
      {
        s.end = now + length;
        return;
      }
    }
    g_shown.push_back({&it->second, now, now + length, enemy, radio_menu, story});
    while (g_shown.size() > kShown)
    {
      auto ordinary = std::find_if(g_shown.begin(), g_shown.end(), [](const Shown &s) { return !s.story; });
      g_shown.erase(ordinary == g_shown.end() ? g_shown.begin() : ordinary);
    }
    g_active = true;
  }
} // namespace

extern "C" REX_FUNC(__imp__sub_8313EA18);
extern "C" REX_FUNC(sub_8313EA18)
{
  if (REXCVAR_GET(ao2_subtitles) || REXCVAR_GET(ao2_subtitles_log))
  {
    OnMedia(base, ctx.r3.u32, ctx.r4.u32);
  }
  __imp__sub_8313EA18(ctx, base);
}

// Movie player: open a movie (r3 = player, r5 = its name).
extern "C" REX_FUNC(__imp__sub_82BF1E60);
extern "C" REX_FUNC(sub_82BF1E60)
{
  uint32_t player = ctx.r3.u32, name_at = ctx.r5.u32;
  std::string name;
  if (player && name_at)
  {
    const uint8_t *at = Host(base, name_at);
    for (uint32_t i = 0; i < 260 && at[i]; ++i)
    {
      name += char(at[i]);
    }
    name = Lower(name);
    if (size_t slash = name.find_last_of("\\/"); slash != std::string::npos)
    {
      name.erase(0, slash + 1);
    }
    if (name.ends_with(".bik"))
    {
      name.resize(name.size() - 4);
    }
  }
  if (REXCVAR_GET(ao2_subtitles) && player && name_at)
  {
    g_base = base;
    std::lock_guard lock(g_mutex);
    SyncTable();
    auto it = g_movies.find(name);
    g_movie = it == g_movies.end() ? nullptr : &it->second;
    g_player = g_movie ? player : 0;
    if (REXCVAR_GET(ao2_subtitles_log))
    {
      REXLOG_INFO("subtitles: movie {}{}", name, g_movie ? "" : " (no subtitles)");
    }
  }
  __imp__sub_82BF1E60(ctx, base);
  if (player)
    ao2::skip::MovieOpened(player, Load32(base, player + 88), name);
}

namespace ao2::subs
{
  void RadioPlaybackStopped()
  {
    std::lock_guard lock(g_mutex);
    std::erase_if(g_shown, [](const Shown &s) { return s.radio_menu; });
    g_active = !g_shown.empty();
  }

  std::string_view LanguageSetting()
  {
    const std::string lang = REXCVAR_GET(ao2_subtitles_language);
    if (lang == "ru" || lang == "ru_mat")
    {
      return "ru";
    }
    return lang == "en" ? "en" : "auto";
  }

  void AddFonts(ImFontAtlas *atlas)
  {
    static const ImWchar kRanges[] = {
        0x0020, 0x00FF, // Basic Latin, Latin-1
        0x0400, 0x04FF, // Cyrillic
        0x2010, 0x205E, // punctuation (—, …, «»)
        0,
    };
    float screen = std::clamp(float(GetSystemMetrics(SM_CYSCREEN)) / 1080.0f, 1.0f, 2.5f);
    float size = kBaseSize * screen * float(std::clamp(REXCVAR_GET(ao2_subtitles_scale), 0.5, 2.0));
    g_font = nullptr;
    // Bahnschrift (Windows 10 and later): its default instance is the
    // regular weight (Draw emboldens it a little).
    for (const char *path : {"C:\\Windows\\Fonts\\bahnschrift.ttf", "C:\\Windows\\Fonts\\seguisb.ttf",
                             "C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arialbd.ttf"})
    {
      if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
      {
        continue;
      }
      ImFontConfig config;
      config.OversampleH = 3;
      config.OversampleV = 1;
      if ((g_font = atlas->AddFontFromFileTTF(path, size, &config, kRanges)))
      {
        break;
      }
    }
  }

  bool Active()
  {
    return g_active.load(std::memory_order_relaxed) ||
           (REXCVAR_GET(ao2_subtitles) && g_player.load(std::memory_order_relaxed) && MovieTime() >= 0.0f);
  }

  void Draw()
  {
    Clock::time_point now = Clock::now();
    struct Item
    {
      std::string text;
      float alpha;
    };
    std::vector<Item> items;
    {
      std::lock_guard lock(g_mutex);
      const bool cinematic = ao2::skip::DirectedMatineePlaying();
      std::erase_if(g_shown, [&](const Shown &s) { return s.end <= now || (cinematic && s.enemy); });
      g_active = !g_shown.empty();
      if (!REXCVAR_GET(ao2_subtitles))
      {
        g_shown.clear();
        g_active = false;
      }
      for (const Shown &s : g_shown)
      {
        float elapsed = std::chrono::duration<float>(now - s.start).count();
        float in = elapsed / kFade;
        float out = std::chrono::duration<float>(s.end - now).count() / kFade;
        // The part being said.
        const std::string *text = nullptr;
        float part_start = 0.0f;
        for (const auto &[at, piece] : s.line->parts)
        {
          if (!text || at <= elapsed)
          {
            text = &piece;
            part_start = at;
          }
        }
        if (text)
        {
          if (part_start > 0.0f)
          {
            in = std::min(in, (elapsed - part_start) / kFade); // a later part fades in too
          }
          items.push_back({*text, ao2::ui::Clamp01(std::min(in, out))});
        }
      }
      if (float t = g_movie && REXCVAR_GET(ao2_subtitles) ? MovieTime() : -1.0f; t >= 0.0f)
      {
        for (const MovieLine &m : *g_movie)
        {
          if (t >= m.start && t < m.end)
          {
            items.push_back({m.text, ao2::ui::Clamp01(std::min(t - m.start, m.end - t) / kFade)});
          }
        }
      }
    }
    if (items.empty())
    {
      return;
    }

    ImFont *font = g_font ? g_font : ImGui::GetFont();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    float scale = std::clamp(vp->Size.y / 1080.0f, 0.5f, 2.5f);
    float size = kBaseSize * scale * float(std::clamp(REXCVAR_GET(ao2_subtitles_scale), 0.5, 2.0));
    float wrap = std::min(vp->Size.x * 0.7f, size * 34.0f);
    float gap = size * 0.3f;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    // The outline and the shadow: copies of the text around it (8 directions)
    // and below right, wider and fainter for the shadow's soft edge.
    static const ImVec2 kRing[] = {{1, 0}, {0.707f, 0.707f}, {0, 1}, {-0.707f, 0.707f},
                                   {-1, 0}, {-0.707f, -0.707f}, {0, -1}, {0.707f, -0.707f}};
    float px = std::max(1.0f, size / 34.0f); // a pixel of the text at its size
    float outline = 1.6f * px, bold = 0.6f * px;
    ImVec2 drop(1.5f * px, 2.5f * px);

    // Bottom up: the newest line lowest.
    float bottom = vp->Pos.y + vp->Size.y * kBottom;
    for (auto item = items.rbegin(); item != items.rend(); ++item)
    {
      // Wrapped into rows, each centred.
      std::vector<std::pair<const char *, const char *>> rows;
      const char *p = item->text.c_str(), *end = p + item->text.size();
      while (p < end)
      {
        const char *cut = font->CalcWordWrapPosition(size, p, end, wrap);
        if (cut == p)
        {
          cut = p + 1;
        }
        const char *row_end = cut;
        while (row_end > p && row_end[-1] == ' ')
        {
          --row_end;
        }
        rows.emplace_back(p, row_end);
        p = cut;
        while (p < end && *p == ' ')
        {
          ++p;
        }
      }
      float row_h = size * 1.08f;
      float top = bottom - rows.size() * row_h;
      for (size_t r = 0; r < rows.size(); ++r)
      {
        ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0.0f, rows[r].first, rows[r].second);
        float x = vp->Pos.x + (vp->Size.x - sz.x) * 0.5f;
        float y = top + r * row_h;
        x = std::floor(x);
        y = std::floor(y);
        const char *a = rows[r].first, *b = rows[r].second;
        // The soft shadow: a wide faint ring below right, then a tighter one.
        ImU32 haze = ao2::ui::Fade(IM_COL32(0, 0, 0, 34), item->alpha);
        ImU32 shadow = ao2::ui::Fade(IM_COL32(0, 0, 0, 70), item->alpha);
        for (const ImVec2 &d : kRing)
        {
          dl->AddText(font, size, ImVec2(x + drop.x + d.x * 3.5f * px, y + drop.y + d.y * 3.5f * px), haze, a, b);
        }
        for (const ImVec2 &d : kRing)
        {
          dl->AddText(font, size, ImVec2(x + drop.x + d.x * 1.5f * px, y + drop.y + d.y * 1.5f * px), shadow, a, b);
        }
        // The outline, close and dark.
        ImU32 edge = ao2::ui::Fade(IM_COL32(8, 8, 6, 200), item->alpha);
        for (const ImVec2 &d : kRing)
        {
          dl->AddText(font, size, ImVec2(x + d.x * outline, y + d.y * outline), edge, a, b);
          dl->AddText(font, size, ImVec2(x + bold + d.x * outline, y + d.y * outline), edge, a, b);
        }
        // The text: warm white, drawn twice a fraction apart for a heavier stem.
        ImU32 ink = ao2::ui::Fade(IM_COL32(242, 236, 220, 255), item->alpha);
        dl->AddText(font, size, ImVec2(x, y), ink, a, b);
        dl->AddText(font, size, ImVec2(x + bold, y), ink, a, b);
      }
      bottom = top - gap;
    }
  }
} // namespace ao2::subs
