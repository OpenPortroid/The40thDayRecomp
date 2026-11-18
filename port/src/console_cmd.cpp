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
// Checkpoint names are the folders of AO3Game\Checkpoints (00_00 ... 07_03;
// the campaign starts at 01_00).
//
// The loaded checkpoint becomes the profile's current one when the game
// saves it - use a separate --user_data_root to keep a real campaign intact.
// Not in online co-op (a command on one machine only desyncs the lockstep).
#include "console_cmd.h"

#include "coop.h"
#include "cutscene_skip.h"
#include "guest_call.h"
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
  constexpr auto kMenuSettle = std::chrono::seconds(2);
  constexpr auto kLoadLimit = std::chrono::minutes(3);
  constexpr auto kBackStep = std::chrono::milliseconds(1200); // between the B presses
  constexpr auto kBackLimit = std::chrono::seconds(10);       // then the load goes ahead anyway

  // A checkpoint waiting for the front end to be backed out to its main menu.
  std::string g_pending_checkpoint;
  clock::time_point g_pending_since{}, g_pending_press{};

  // A front-end screen past the main menu is on top (its movie is not closed
  // by the level change).
  bool DeepFrontEnd()
  {
    std::string top = ao2::menumouse::TopScreen();
    return top.rfind("AO3Screens.F", 0) == 0 && top != "AO3Screens.F00_TitleScreen" &&
           top != "AO3Screens.F01_MainMenu";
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

  // Travels to `url` as the game's own checkpoint loads do.
  bool Travel(PPCContext &ctx, uint8_t *base, const std::string &url)
  {
    uint32_t world = LoadU32(base, kWorld);
    uint32_t a = world ? LoadU32(base, world + 80) : 0;
    uint32_t b = a ? LoadU32(base, a + 140) : 0;
    uint32_t target = b ? LoadU32(base, b) : 0;
    if (!target || url.size() > 400)
    {
      Logf("travel: no target (world %08X) or bad URL: %s\n", world, url.c_str());
      return false;
    }
    uint32_t top = ScratchStack(ctx);
    uint32_t string = top + 256;
    MakeString(ctx, base, top, string, top + 320, url);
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
    char name[64];
    if (std::sscanf(line.c_str(), "checkpoint %63s", name) == 1)
    {
      if (DeepFrontEnd())
      {
        g_pending_checkpoint = name;
        g_pending_since = clock::now();
        g_pending_press = {};
        Logf("checkpoint %s: backing out of %s to the main menu first\n", name, ao2::menumouse::TopScreen().c_str());
        Remember(line, "back to the main menu first", true);
        return true;
      }
      bool ok = ao2::console::LoadCheckpoint(ctx, base, name);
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
    if (line.rfind("travel ", 0) == 0)
    {
      bool ok = Travel(ctx, base, line.substr(7));
      Remember(line, ok ? "" : "no travel target", ok);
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
    static clock::time_point since{}, next_skip{}, deadline{};
    if (state == kDone)
    {
      return;
    }
    std::string checkpoint = REXCVAR_GET(ao2_start_checkpoint);
    auto now = clock::now();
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
    if (now - since <= kMenuSettle)
    {
      return;
    }
    since = now;
    if (title)
    {
      // Pressed again if the title screen stays (kMenu).
      Logf("start checkpoint: START on the title screen%s\n", state == kLoading ? " over the level" : "");
      ao2::input::Run("start");
      state = state == kLoading ? kDone : kMenu;
    }
    else if (state == kMenu)
    {
      Exec(ctx, base, "checkpoint " + checkpoint);
      deadline = now + kLoadLimit;
      state = kLoading;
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
    if (ao2::coop::InNetworkGame(base))
    {
      return;
    }

    StartCheckpoint(ctx, base);

    if (!g_pending_checkpoint.empty())
    {
      auto now = clock::now();
      if (DeepFrontEnd() && now - g_pending_since < kBackLimit)
      {
        if (now - g_pending_press >= kBackStep)
        {
          g_pending_press = now;
          ao2::input::Run("b");
        }
      }
      else if (now - g_pending_press >= kBackStep || now - g_pending_since >= kBackLimit)
      {
        // On the main menu, and its intro under way: the travel after a step.
        std::string name = std::move(g_pending_checkpoint);
        g_pending_checkpoint.clear();
        bool ok = ao2::console::LoadCheckpoint(ctx, base, name);
        Logf("checkpoint %s: from %s%s\n", name.c_str(), ao2::menumouse::TopScreen().c_str(), ok ? "" : " (no travel target)");
      }
    }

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
  constexpr const char *kKey = "CheckpointToLoad=";
  size_t at = url.find(kKey);
  if (coop_start_done || checkpoint.empty() || players < 2 || url.rfind("Checkpoint?", 0) != 0)
  {
    __imp__sub_824A79E0(ctx, base);
    return;
  }
  coop_start_done = true;
  // The lobby's start names no checkpoint (Checkpoint?LoadSaveGame?
  // UseRiosAsFirst: the save slot's); a restart does.
  std::string rewritten;
  if (at == std::string::npos)
  {
    rewritten = url + "?" + kKey + checkpoint;
  }
  else
  {
    size_t value = at + std::strlen(kKey);
    size_t end = url.find('?', value);
    rewritten = url.substr(0, value) + checkpoint + (end == std::string::npos ? "" : url.substr(end));
  }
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
