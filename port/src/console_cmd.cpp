// console_cmd.cpp - Unreal Engine 3 console commands from outside the game.
//
// Debug tool: commands go to the first local player's PlayerController as
// its ConsoleCommand (vtable +304: FString *result, controller, const FString
// &command, bWriteToLog - the call the game makes for its own "switchlevel"),
// which tries the script's exec functions and then the engine's Exec chain.
// On the game thread, once a frame (game_thread.cpp).
//
// - console.txt in the working folder: one command per line, run on the next
//   frame (the file is deleted). "checkpoint <name>" loads a campaign
//   checkpoint the way the game's own loads do (sub_824DDAD8): the URL
//   Checkpoint?LocalPlayers=1?AutoSpawnPAI=1?LoadSaveGame?CheckpointToLoad=<name>
//   goes to the travel event sub_824A79E0 of [[[GWorld +80] +140]];
//   "set <cvar> <value>" sets one of the port's cvars (tests: the aspect
//   ratio while the game runs);
//   "travel <url>" sends any URL that way; "teleport X Y Z" puts the
//   player's pawn there.
// - Queue(): the same lines from the app.
// - --ao2_start_checkpoint=<name>: the same at startup - the startup movies
//   are skipped and the title screen is passed (see StartCheckpoint).
// - --ao2_coop_start_checkpoint=<name> (both players): the first online co-op
//   game started from the lobby begins at that checkpoint instead of the save
//   slot's - the travel event's URL gets CheckpointToLoad=<name> (see the
//   hook at the end). Both machines rewrite their own travel alike, so the
//   lockstep stays in step; once per run, so a restart after dying reloads
//   the checkpoint reached.
//
// A checkpoint is loaded from the front end's main menu (or the title
// screen): from a screen past it (Options, Campaign...) the level change
// left that screen's movie up over the level (F01 and F00 are closed by it,
// F03_Options is not). So the screen is backed out of first (B, as the
// player would) and the travel waits for the main menu.
//
// Every URL the game travels to goes to console_cmd.log (the travel event).
//
// Campaign checkpoint files in AO3Game\Checkpoints start at 01_00.
//
// The loaded checkpoint becomes the profile's current one when the game
// saves it - use a separate --user_data_root to keep a real campaign intact.
// Not in online co-op (a command on one machine only desyncs the lockstep).
#include "console_cmd.h"
#include "campaign_checkpoints.h"
#include "checkpoint_transition.h"

#include "coop.h"
#include "cutscene_skip.h"
#include "guest_call.h"
#include "gpu/native/renderer.h"
#include "input_script.h"
#include "log_files.h"
#include "menu_mouse.h"
#include "ue3_reflect.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(ao2_story_dlc, false, "Input", "Play DLC after chapter 5 when all players have it and opt in");
REXCVAR_DEFINE_STRING(ao2_start_checkpoint, "", "Debug",
                      "Debug: load this campaign checkpoint (e.g. 02_01) as soon as the title screen is up");
REXCVAR_DEFINE_STRING(ao2_coop_start_checkpoint, "", "Debug",
                      "Debug, both players: the first online co-op game started from the lobby begins at this "
                      "checkpoint (e.g. 05_00) instead of the save slot's");

namespace
{
  using clock = std::chrono::steady_clock;
  using namespace ao2::guest;

  constexpr uint32_t kWorld = 0x837BCE50;          // GWorld
  constexpr uint32_t kFStringFromChars = 0x82401558; // (FString *out, const char *text)
  constexpr uint32_t kFStringFree = 0x82A9BD70;      // FString destructor
  constexpr uint32_t kTravelEvent = 0x824A79E0;      // (object, const FString *url)
  constexpr uint32_t kConsoleCommandSlot = 304;      // PlayerController vtable
  constexpr uint32_t kTitleScreenShown = 0x824D5BF0; // (): AO3Screens.F00_TitleScreen is among the shown screens
  constexpr auto kMenuSettle = std::chrono::milliseconds(2000);
  constexpr auto kLoadLimit = std::chrono::minutes(3);
  constexpr auto kBackStep = std::chrono::milliseconds(1200); // between the B presses
  constexpr auto kBackLimit = std::chrono::seconds(10);       // cancel if the menu is still open

  // A checkpoint waiting for the front end to be backed out to its main menu.
  std::string g_pending_command;
  clock::time_point g_pending_since{}, g_pending_press{};
  bool g_traveled_this_poll = false;
  constexpr std::string_view kMainMenu = "AO3Screens.F01_MainMenu";

  bool DeepFrontEnd(std::string_view top)
  {
    return top.starts_with("AO3Screens.F") && top != "AO3Screens.F00_TitleScreen" && top != kMainMenu;
  }

  std::mutex g_queue_mutex;
  // steady_clock ticks of the last checkpoint load by the port (0: none).
  std::atomic<int64_t> g_checkpoint_load_at{0};
  std::vector<std::string> g_queue;
  std::vector<ao2::console::Entry> g_history; // under g_queue_mutex
  std::vector<std::string> g_travels;         // under g_queue_mutex
  constexpr size_t kHistory = 64;

  void Remember(const std::string &line, const std::string &answer, bool ok)
  {
    std::lock_guard lock(g_queue_mutex);
    g_history.push_back({line, answer, ok});
    if (g_history.size() > kHistory)
    {
      g_history.erase(g_history.begin());
    }
  }

  FILE *Log()
  {
    static FILE *f = ao2::OpenLogFile("console_cmd.log");
    return f;
  }

  template <typename... Args>
  void Logf(const char *format, Args... args)
  {
    if (FILE *f = Log())
    {
      std::fprintf(f, format, args...);
      std::fflush(f);
    }
  }

  // An FString {data, count, max} at `string` holding `text` (scratch memory
  // at `chars` takes the text for the call).
  void MakeString(PPCContext &ctx, uint8_t *base, uint32_t top, uint32_t string, uint32_t chars,
                  const std::string &text)
  {
    std::memset(base + string, 0, 12);
    std::memcpy(base + chars, text.c_str(), text.size() + 1);
    Call(ctx, base, kFStringFromChars, top, string, chars);
  }

  bool InvalidCheckpoint(std::string_view id)
  {
    auto *runtime = rex::Runtime::instance();
    return !runtime || !ao2::checkpoints::Installed(runtime->game_data_root(), runtime->user_data_root(), id);
  }

  bool ValidTravel(const std::string &url)
  {
    const auto option = ao2::checkpoints::FindOption(url);
    return !url.empty() && url.size() <= 400 && !option.duplicate &&
           (option.value == std::string::npos ||
            !InvalidCheckpoint(std::string_view(url).substr(option.value, option.length)));
  }

  // Travels to `url` as the game's own checkpoint loads do.
  bool Travel(PPCContext &ctx, uint8_t *base, const std::string &url)
  {
    if (!ValidTravel(url))
    {
      Logf("travel: invalid, repeated or unavailable campaign checkpoint: %s\n", url.c_str());
      return false;
    }
    uint32_t world = LoadU32(base, kWorld);
    uint32_t a = world ? LoadU32(base, world + 80) : 0;
    uint32_t b = a ? LoadU32(base, a + 140) : 0;
    uint32_t target = b ? LoadU32(base, b) : 0;
    if (!target)
    {
      Logf("travel: no target (world %08X) or bad URL: %s\n", world, url.c_str());
      return false;
    }
    uint32_t top = ScratchStack(ctx);
    uint32_t string = top + 256;
    MakeString(ctx, base, top, string, top + 320, url);
    g_traveled_this_poll = true;
    Call(ctx, base, kTravelEvent, top, target, string);
    Call(ctx, base, kFStringFree, top, string);
    Logf("travel: %s (target %08X)\n", url.c_str(), target);
    return true;
  }

  // Puts the player's pawn (Controller.Pawn +528) at x, y, z as
  // Actor.SetLocation does (its native execSetLocation sub_82A332C0):
  // GWorld->FarMoveActor sub_829F8AF0(r3 = world, r4 = actor, r5 = &location,
  // r6 test, r7 no check, r8 attached move: 0). A Location written directly
  // was put back on the next step.
  bool Teleport(PPCContext &ctx, uint8_t *base, float x, float y, float z)
  {
    constexpr uint32_t kFarMoveActor = 0x829F8AF0;
    uint32_t controller = LocalController(base);
    uint32_t pawn = ao2::ue3::IsLive(base, controller) ? LoadU32(base, controller + 528) : 0;
    uint32_t world = LoadU32(base, kWorld);
    if (!ao2::ue3::IsLive(base, pawn) || !world)
    {
      Logf("teleport: no pawn\n");
      return false;
    }
    uint32_t top = ScratchStack(ctx);
    uint32_t location = top + 256;
    const float xyz[3] = {x, y, z};
    for (int i = 0; i < 3; i++)
    {
      StoreU32(base, location + 4 * i, std::bit_cast<uint32_t>(xyz[i]));
    }
    PPCContext saved = ctx;
    ctx.r1.u64 = top;
    ctx.r3.u64 = world;
    ctx.r4.u64 = pawn;
    ctx.r5.u64 = location;
    ctx.r6.u64 = 0;
    ctx.r7.u64 = 0;
    ctx.r8.u64 = 0;
    rex::runtime::ResolveIndirectFunction(kFarMoveActor)(ctx, base);
    bool moved = ctx.r3.u32 != 0;
    ctx = saved;
    Logf("teleport: pawn %08X to %.0f %.0f %.0f%s\n", pawn, x, y, z, moved ? "" : " (refused: blocked there)");
    return moved;
  }

  bool Exec(PPCContext &ctx, uint8_t *base, const std::string &line)
  {
    const bool checkpoint = line == "checkpoint" || line.starts_with("checkpoint ") || line.starts_with("checkpoint\t");
    const bool travel = line.starts_with("travel ");
    if (checkpoint || travel)
    {
      size_t first = line.find_first_not_of(" \t", checkpoint ? 10 : 7);
      const std::string arg = first == std::string::npos ? "" : line.substr(first, line.find_last_not_of(" \t") - first + 1);
      if (checkpoint ? InvalidCheckpoint(arg) : !ValidTravel(arg))
      {
        Logf("%s: invalid or unavailable campaign checkpoint or URL\n", line.c_str());
        Remember(line, "invalid or unavailable campaign checkpoint or URL", false);
        return false;
      }
      if (!g_pending_command.empty() || g_traveled_this_poll)
      {
        Logf("%s: another travel is already pending\n", line.c_str());
        Remember(line, "another travel is already pending", false);
        return false;
      }
      if (checkpoint || ao2::checkpoints::FindOption(arg).value != std::string::npos)
      {
        const auto top = ao2::menumouse::TopScreen();
        if (DeepFrontEnd(top))
        {
          g_pending_command = line;
          g_pending_since = clock::now();
          g_pending_press = {};
          Logf("%s: backing out of %s to the main menu first\n", line.c_str(), top.c_str());
          Remember(line, "back to the main menu first", true);
          return true;
        }
      }
      bool ok = checkpoint ? ao2::console::LoadCheckpoint(ctx, base, arg) : Travel(ctx, base, arg);
      Remember(line, ok ? "" : "no travel target", ok);
      return ok;
    }
    char cvar[64], value[192];
    if (std::sscanf(line.c_str(), "set %63s %191[^\n]", cvar, value) == 2)
    {
      bool ok = rex::cvar::SetFlagByName(cvar, value);
      Logf("set %s %s%s\n", cvar, value, ok ? "" : " (no such cvar)");
      Remember(line, ok ? "" : "no such cvar", ok);
      return ok;
    }
    float x, y, z;
    if (std::sscanf(line.c_str(), "teleport %f %f %f", &x, &y, &z) == 3)
    {
      bool ok = Teleport(ctx, base, x, y, z);
      Remember(line, ok ? "" : "no pawn, or blocked there", ok);
      return ok;
    }
    uint32_t controller = LocalController(base);
    uint32_t vtable = ao2::ue3::IsLive(base, controller) ? LoadU32(base, controller) : 0;
    if (!vtable || line.size() > 400)
    {
      Logf("no player controller for: %s\n", line.c_str());
      Remember(line, "no player controller", false);
      return false;
    }
    uint32_t top = ScratchStack(ctx);
    uint32_t command = top + 256, result = top + 272;
    MakeString(ctx, base, top, command, top + 320, line);
    std::memset(base + result, 0, 12);
    Call(ctx, base, LoadU32(base, vtable + kConsoleCommandSlot), top, result, controller, command, 1);
    uint32_t text = LoadU32(base, result);
    uint32_t count = LoadU32(base, result + 4);
    std::string answer = text && count > 1 && count < 4096 ? std::string(reinterpret_cast<const char *>(base + text), count - 1) : "";
    Logf("exec \"%s\"%s%s\n", line.c_str(), answer.empty() ? "" : " -> ", answer.c_str());
    Remember(line, answer, true);
    Call(ctx, base, kFStringFree, top, result);
    Call(ctx, base, kFStringFree, top, command);
    return true;
  }

  // The start checkpoint. The startup movies are skipped; on the title
  // screen START is pressed (the game takes no travel before that), the
  // checkpoint loads from the main menu, and the title screen the game shows
  // again over the loaded level gets its START too.
  void StartCheckpoint(PPCContext &ctx, uint8_t *base)
  {
    enum State { kTitle, kMenu, kLoading, kDone };
    static State state = kTitle;
    static bool initial_brightness_confirmed = false;
    static clock::time_point since{}, next_skip{}, deadline{};
    if (state == kDone)
    {
      return;
    }
    std::string checkpoint = REXCVAR_GET(ao2_start_checkpoint);
    auto now = clock::now();
    // Avoid probing the filesystem every frame while the front end loads.
    static std::string checked;
    if (!checkpoint.empty() && checkpoint != checked)
    {
      if (InvalidCheckpoint(checkpoint))
      {
        Logf("start checkpoint: invalid or unavailable: %s\n", checkpoint.c_str());
        state = kDone;
        return;
      }
      checked = checkpoint;
    }
    if (checkpoint.empty() || (state == kLoading && now > deadline))
    {
      state = kDone;
      return;
    }
    if (ao2::skip::MoviePlaying())
    {
      since = {};
      if (now >= next_skip)
      {
        next_skip = now + std::chrono::seconds(1);
        ao2::skip::Request();
      }
      return;
    }
    bool player = LocalController(base) != 0;
    bool title = player && Call(ctx, base, kTitleScreenShown, ScratchStack(ctx), 0) != 0;
    // What is on the screen has to stay for a while (screens fade in, and the
    // title screen takes START only once it is ready).
    static bool last_title = false;
    if (!player || title != last_title || since == clock::time_point{})
    {
      last_title = title;
      since = now;
      return;
    }
    // Only the direct-start path drives the front end. Never travel
    // through the gap between the title, brightness and main movies.
    // F06 is visible before it accepts Confirm. Keep the normal delay
    // there and on the title. Once confirmed, F01 itself gates travel.
    auto settle = kMenuSettle;
    if (state == kMenu && !title &&
        (initial_brightness_confirmed || ao2::menumouse::TopScreen() == kMainMenu))
      settle = std::chrono::milliseconds(200);
    if (title && state == kMenu)
      settle = std::chrono::milliseconds(500);
    if (now - since <= settle)
    {
      return;
    }
    since = now;
    if (title)
    {
      // Pressed again if the title screen stays (kMenu).
      Logf("start checkpoint: START on the title screen%s\n", state == kLoading ? " over the level" : "");
      ao2::input::Run("start");
      if (state == kTitle)
        deadline = now + kLoadLimit;
      state = state == kLoading ? kDone : kMenu;
    }
    else if (state == kMenu)
    {
      // On a fresh profile the first-run brightness screen has only Confirm.
      // Back cannot dismiss it, so travel would leave it over the level.
      // Only direct checkpoint startup accepts the initial value.
      const auto top = ao2::menumouse::TopScreen();
      if (top != kMainMenu && (initial_brightness_confirmed || top != "AO3Screens.F06_VideoSettings"))
      {
        if (now >= deadline)
        {
          Logf("start checkpoint: main menu did not open before travel\n");
          state = kDone;
        }
        return;
      }
      if (top == "AO3Screens.F06_VideoSettings")
      {
        initial_brightness_confirmed = true;
        deadline = now + kLoadLimit;
        Logf("start checkpoint: confirming initial brightness before travel\n");
        ao2::input::Run("a");
        return;
      }
      const bool accepted = Exec(ctx, base, "checkpoint " + checkpoint);
      deadline = now + kLoadLimit;
      state = accepted ? kLoading : kDone;
    }
  }

  std::vector<std::string> TakeFile()
  {
    std::vector<std::string> lines;
    FILE *f = std::fopen("console.txt", "rb");
    if (!f)
    {
      return lines;
    }
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), f))
    {
      std::string line = buffer;
      while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' '))
      {
        line.pop_back();
      }
      size_t start = line.find_first_not_of(" \t\xEF\xBB\xBF");
      if (start != std::string::npos && line[start] != '#')
      {
        lines.push_back(line.substr(start));
      }
    }
    std::fclose(f);
    std::remove("console.txt");
    return lines;
  }
} // namespace

namespace ao2::console
{
  void Poll(PPCContext &ctx, uint8_t *base)
  {
    g_traveled_this_poll = false;
    const bool online = ao2::coop::InNetworkGame(base);
    if (!g_pending_command.empty())
    {
      const auto now = clock::now();
      const auto top = ao2::menumouse::TopScreen();
      const bool ready = top == kMainMenu && now - g_pending_press >= kBackStep;
      if (online || (!ready && now - g_pending_since >= kBackLimit))
      {
        const char *reason = online ? "network session started" : "main menu did not open in time";
        Logf("%s: cancelled (%s), screen %s\n", g_pending_command.c_str(), reason, top.c_str());
        Remember(g_pending_command, reason, false);
        g_pending_command.clear();
      }
      else if (ready)
      {
        std::string command;
        command.swap(g_pending_command);
        Exec(ctx, base, command);
      }
      else if (DeepFrontEnd(top) && now - g_pending_press >= kBackStep)
      {
        g_pending_press = now;
        ao2::input::Run("b");
      }
    }
    if (online)
      return;

    StartCheckpoint(ctx, base);

    std::vector<std::string> queued;
    {
      std::lock_guard lock(g_queue_mutex);
      queued.swap(g_queue);
    }
    for (const std::string &line : queued)
    {
      Exec(ctx, base, line);
    }

    // console.txt, checked a few times per second.
    static clock::time_point next_check{};
    auto now = clock::now();
    if (now < next_check)
    {
      return;
    }
    next_check = now + std::chrono::milliseconds(250);
    for (const std::string &line : TakeFile())
    {
      Exec(ctx, base, line);
    }
  }

  bool LoadCheckpoint(PPCContext &ctx, uint8_t *base, const std::string &name)
  {
    if (!ao2::checkpoints::ValidId(name))
      return false;
    bool ok = Travel(ctx, base, "Checkpoint?LocalPlayers=1?AutoSpawnPAI=1?LoadSaveGame?CheckpointToLoad=" + name);
    if (ok)
    {
      g_checkpoint_load_at.store(clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    }
    return ok;
  }

  bool CheckpointLoadRecent()
  {
    int64_t at = g_checkpoint_load_at.load(std::memory_order_relaxed);
    return at != 0 && clock::now() - clock::time_point(clock::duration(at)) < std::chrono::seconds(30);
  }

  void Queue(std::string line)
  {
    std::lock_guard lock(g_queue_mutex);
    g_queue.push_back(std::move(line));
  }

  std::vector<Entry> History()
  {
    std::lock_guard lock(g_queue_mutex);
    return g_history;
  }

  std::vector<std::string> Travels()
  {
    std::lock_guard lock(g_queue_mutex);
    return g_travels;
  }
} // namespace ao2::console

bool ao2::coop::LocalStoryDlc()
{
  auto *runtime = rex::Runtime::instance();
  return REXCVAR_GET(ao2_story_dlc) && runtime &&
         ao2::checkpoints::StoryInstalled(runtime->game_data_root(), runtime->user_data_root());
}

namespace
{
  // TU3 UAO2SeqAct_BeginChapterTransition (constructor 824B2070).
  // Only change the live Kismet action when it fires. Chapter select,
  // save loads and the native transition between the two DLC maps stay intact.
  void StoryTransition(PPCContext &ctx, uint8_t *base, uint32_t action)
  {
    constexpr auto cls = "AO2SeqAct_BeginChapterTransition";
    const auto level = ao2::ue3::PropertyOffset(base, cls, "CurrentLevel", true);
    const auto target = ao2::ue3::PropertyOffset(base, cls, "CheckpointToLoad", true);
    if (level < 0 || target < 0)
      return;

    const auto chapter = LoadU32(base, action + level);
    const auto field = action + target;
    const auto data = LoadU32(base, field);
    const auto count = LoadU32(base, field + 4);
    if (count > 6 || (count && (!data || !ao2::ue3::IsReadableRange(base, data, count) || base[data + count - 1])))
      return;
    std::string_view original;
    if (count)
      original = {reinterpret_cast<const char *>(base + data), count - 1};
    const auto next = ao2::checkpoints::StoryDestination(chapter, original);
    if (next.empty())
      return;
    const bool online = ao2::coop::InNetworkGame(base);
    // Never apply a second, machine-local veto after a lockstep decision.
    if (online ? !ao2::coop::StoryDlcAgreed(base) : !ao2::coop::LocalStoryDlc())
    {
      if (online)
        Logf("story DLC: chapter %u, no mutual confirmation, keeping original route\n", chapter);
      return;
    }

    // The latent action owns its FString until the level is unloaded.
    const auto top = ScratchStack(ctx);
    Call(ctx, base, kFStringFree, top, field);
    MakeString(ctx, base, top, field, top + 320, std::string(next));
    Logf("story DLC: chapter %u -> %s\n", chapter, next.data());
  }
}

extern "C" REX_FUNC(__imp__sub_82A557D0);
extern "C" REX_FUNC(sub_82A557D0)
{
  if (LoadU32(base, ctx.r3.u32) == 0x82030EE0)
    StoryTransition(ctx, base, ctx.r3.u32);
  __imp__sub_82A557D0(ctx, base);
}

// The travel event (r3 = object, r4 = FString *url: data, count, max): every
// URL the game travels to goes to console_cmd.log with the lockstep frame. In
// online co-op the first URL with a checkpoint gets ao2_coop_start_checkpoint
// (see the top).
extern "C" REX_FUNC(__imp__sub_824A79E0);
extern "C" REX_FUNC(sub_824A79E0)
{
  uint32_t string = ctx.r4.u32;
  uint32_t data = string ? LoadU32(base, string) : 0;
  uint32_t count = string ? LoadU32(base, string + 4) : 0;
  if (!data || count == 0 || count >= 512)
  {
    __imp__sub_824A79E0(ctx, base);
    return;
  }
  const char *chars = reinterpret_cast<const char *>(base + data);
  std::string url(chars, strnlen(chars, count));
  uint32_t players = ao2::coop::SessionPlayers(base);
  Logf("travel event (frame %u, %u player(s) in session): %s\n", ao2::coop::SyncFrame(base), players, url.c_str());
  if (url.starts_with("Checkpoint?"))
  {
    const auto target = ao2::checkpoints::FindOption(url);
    ao2::gpu::RendererPrepareCampaignTargets(!target.duplicate && target.value != std::string::npos &&
                                            url.compare(target.value, target.length, "02_051") == 0);
  }
  {
    std::lock_guard lock(g_queue_mutex);
    g_travels.push_back(url);
    if (g_travels.size() > 16)
    {
      g_travels.erase(g_travels.begin());
    }
  }

  static bool coop_start_done = false;
  std::string checkpoint = REXCVAR_GET(ao2_coop_start_checkpoint);
  if (coop_start_done || checkpoint.empty() || players < 2 || !url.starts_with("Checkpoint?"))
  {
    __imp__sub_824A79E0(ctx, base);
    return;
  }
  coop_start_done = true;
  const auto option = ao2::checkpoints::FindOption(url);
  if (option.duplicate || InvalidCheckpoint(checkpoint))
  {
    Logf("co-op start: ignoring unavailable or ambiguous override: %s\n", checkpoint.c_str());
    __imp__sub_824A79E0(ctx, base);
    return;
  }
  std::string rewritten = url;
  if (option.value == std::string::npos)
    rewritten.append("?").append(ao2::checkpoints::kKey).append(checkpoint);
  else
    rewritten.replace(option.value, option.length, checkpoint);
  Logf("co-op start: %s -> %s\n", url.c_str(), rewritten.c_str());
  uint32_t top = ScratchStack(ctx);
  uint32_t replacement = top + 256;
  MakeString(ctx, base, top, replacement, top + 320, rewritten);
  uint32_t object = ctx.r3.u32;
  PPCContext saved = ctx;
  ctx.r1.u64 = top;
  ctx.r3.u64 = object;
  ctx.r4.u64 = replacement;
  __imp__sub_824A79E0(ctx, base);
  uint64_t result = ctx.r3.u64;
  Call(ctx, base, kFStringFree, top, replacement);
  ctx = saved;
  ctx.r3.u64 = result;
}

REXCVAR_DEFINE_BOOL(ao2_checkpoint_copy_trace, false, "Debug",
                    "Trace campaign transition metadata without logging profile text");

namespace
{
  // The delayed transition survives a fast second travel. Its +32 can
  // then point into a freed level or even to a different UObject. The
  // guest already supports a null checkpoint (82DDD9E8 and 82DDDB30).
  // Discard only the stale reference, never edit the former actor.
  void ValidateCheckpoint(uint8_t *base, uint32_t owner, const char *phase)
  {
    using ao2::guest::LoadU32;
    const uint32_t actor = LoadU32(base, owner + 32);
    if (!actor)
      return;
    const bool live = ao2::ue3::IsLive(base, actor);
    const uint32_t cls = live ? ao2::ue3::FindClass(base, "TCCheckpoint") : 0;
    const bool wrong_class = cls && !ao2::ue3::IsA(base, actor, cls);
    const char *reason = !live ? "expired" : wrong_class ? "reused" : nullptr;
    if (!reason && cls)
      reason = ao2::checkpoints::TransitionError(base, actor, LoadU32, ao2::ue3::IsReadableRange);
    if (reason)
      ao2::guest::StoreU32(base, owner + 32, 0);
    if (reason || REXCVAR_GET(ao2_checkpoint_copy_trace))
    {
      if (FILE *log = ao2::OpenLogFile("checkpoint_trace.log", "a"))
      {
        std::fprintf(log, "%s owner=%08X actor=%08X class=%08X %s\n", phase, owner, actor, cls,
                     reason ? reason : cls ? "retained" : "class not loaded");
        std::fclose(log);
      }
    }
  }
}

extern "C" REX_FUNC(__imp__sub_82DDD580);
extern "C" REX_FUNC(sub_82DDD580)
{
  ValidateCheckpoint(base, ctx.r3.u32, "tick");
  __imp__sub_82DDD580(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_829DE8D0);
extern "C" REX_FUNC(sub_829DE8D0)
{
  const bool transition = ctx.lr == 0x82DDDA08;
  const uint32_t owner = ctx.r24.u32;
  __imp__sub_829DE8D0(ctx, base);
  if (transition)
    ValidateCheckpoint(base, owner, "after callbacks");
}
