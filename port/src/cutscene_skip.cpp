// cutscene_skip.cpp - Skip cutscenes and movies by holding Enter or gamepad B.
//
// The game has two kinds of cutscenes, and the skip key ends whichever is
// playing:
//
// - Full-screen Bink movies (the logos at startup, level intros). The movie
//   player's tick sub_82BF3EA8 (rendering thread, r3 = player; Bink handle at
//   +88: frame count +8, current frame +12) ends a movie that is not looping
//   (+64 & 0x80) when the current frame reaches the frame count: it stops the
//   player (sub_82BF1098), tells the world and returns 0. A skip makes the
//   current frame the last one, so the movie ends on that path - exactly as
//   if it had played through (the next movie of a playlist follows). Looping
//   movies (the loading screen) are the game's own wait and are left alone.
//   The startup logos take a tap. ao2_skip_startup_movies skips them
//   automatically, and ao2_auto_skip_cutscenes also skips other movies and
//   offline in-engine cinematics.
//
// - In-engine cinematics (Kismet matinees, USeqAct_Interp). Unreal Engine 3
//   ends them with the console command CANCELMATINEE (ULocalPlayer::Exec,
//   sub_82BC9CB8, called through the local player's FExec at +60): while the
//   player's controller is in cinematic mode every playing and skippable
//   matinee (+312: 0x80000000 playing, 0x00200000 skippable) with the player
//   in one of its groups jumps to its end, and the game info gets
//   MatineeCancelled. The game never sends the command itself and most of
//   its matinees are not marked skippable, so playing matinees are marked
//   skippable for the duration of the command. For camera sequences that the
//   command misses, use the same end-of-sequence jump as CANCELMATINEE.
//
// Online co-op is a lockstep simulation (coop.h). A movie is outside of it:
// the player who skipped waits on a black screen until the partner's movie
// ended, so the skip is passed on (coop_invite.h SendSkip) and the partner's
// game ends its movie too - it takes the notice only from a game on the same
// lockstep frame, i.e. its own partner. An in-engine cinematic is part of the
// simulation, and ending it on one machine would desync the game: with a
// partner connected the key leaves those alone.
#include "cutscene_skip.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>

#include "coop.h"
#include "coop_invite.h"
#include "game_constants.h"
#include "perf_host.h"
#include "ue3_reflect.h"

namespace ao2::skip
{
  bool HasDirector(const uint8_t *base, uint32_t matinee);
}

REXCVAR_DEFINE_BOOL(ao2_skip_fires_events, true, "Input",
                    "A skipped in-engine cinematic still fires the events it would have fired up to its end (level "
                    "streaming, mesh swaps)");

REXCVAR_DEFINE_BOOL(ao2_skip_startup_movies, false, "Input", "The startup logo movies are skipped without a key");
REXCVAR_DEFINE_BOOL(ao2_auto_skip_cutscenes, false, "Input",
                    "Every cutscene is skipped without a key: full-screen movies and, in single player, in-engine "
                    "cinematics");

namespace
{
  using clock = std::chrono::steady_clock;

  // A press nobody acted on within this time is dropped (not in a cutscene).
  constexpr auto kRequestLifetime = std::chrono::milliseconds(500);
  constexpr auto kSkipHold = std::chrono::seconds(1);
  // The game thread leaves the request to the movie player while that ticked
  // a movie this recently.
  constexpr auto kMovieActive = std::chrono::milliseconds(250);
  // The partner's skip waits this long for this game's movie (it may still be
  // loading the level), and counts for a game this many lockstep frames apart.
  constexpr auto kRemoteLifetime = std::chrono::seconds(20);
  constexpr uint32_t kRemoteFrames = 600;

  // Movie player.
  constexpr uint32_t kMovieLooping = 0x80; // player +64
  constexpr uint32_t kMovieMinFrame = 8;   // Bink frame from which a movie may be ended
  constexpr uint32_t kMovieInLevelFrames = 300;

  // Matinees.
  constexpr uint32_t kObjects = 0x83780308;          // GObjObjects (data, count)
  constexpr uint32_t kInterpClass = 0x837B9804;      // cached USeqAct_Interp::StaticClass()
  constexpr uint32_t kInterpIterator = 0x82A28CE8;   // TObjectIterator<USeqAct_Interp>(r3 = iterator): fills the cache
  constexpr uint32_t kLocalPlayerExec = 0x82BC9CB8;  // (FExec* = local player + 60, command, output device)
  constexpr uint32_t kInterpFlags = 312;
  constexpr uint32_t kInterpPlaying = 0x80000000;
  constexpr uint32_t kInterpPaused = 0x40000000;
  constexpr uint32_t kInterpLooping = 0x20000000;
  constexpr uint32_t kInterpReverse = 0x02000000;
  constexpr uint32_t kInterpSkippable = 0x00200000;
  constexpr uint32_t kInterpRate = 300, kInterpPosition = 304, kInterpData = 316;
  constexpr uint32_t kInterpLength = 148; // UInterpData
  constexpr uint32_t kSetInterpPosition = 0x829BAF28;
  constexpr float kEndLead = 0.1f; // CANCELMATINEE leaves this to the normal end-of-sequence tick.

  std::atomic<int64_t> g_request{0};      // clock ticks of the last press, 0 = none
  std::atomic<int64_t> g_enter_press{0};  // held Enter press, consumed at most once
  std::atomic<uint64_t> g_startup_logo{0}; // player and Bink handle of the startup logo
  std::atomic<uint64_t> g_story_intro{0};  // the story intro can play before a controller exists
  std::atomic<int64_t> g_logo_press{0};    // a tap can begin and end between movie ticks
  std::atomic<int64_t> g_remote{0};       // clock ticks of the partner's skip, 0 = none
  std::atomic<int64_t> g_movie_ticked{0}; // clock ticks of the last tick of a playing movie
  std::atomic<int64_t> g_movie_playing{0}; // the same, movies that end by themselves only
  std::atomic<bool> g_story_matinee{false};
  // Any matinee plays (GameThreadTick's check, every 250 ms).
  std::atomic<bool> g_any_matinee{false};
  std::atomic<bool> g_directed_matinee{false};
  // Game thread only. Paused and looping sequences still count for the overlays.
  bool g_advanceable_matinee = false;
  bool g_advanceable_camera = false;
  std::atomic<int64_t> g_story_started{0}; // clock ticks of the last story matinee's start
  // Longer than a scene: the level's background matinees, which play on from its start.
  constexpr auto kStoryMatineeTime = std::chrono::seconds(60);
  rex::ui::Window *g_window = nullptr;

  // One file for every instantiation of Logf.
  FILE *LogFile()
  {
    static FILE *f = std::fopen("cutscene_skip.log", "w");
    return f;
  }

  template <typename... Args>
  void Logf(const char *format, Args... args)
  {
    FILE *f = LogFile();
    if (f)
    {
      std::fprintf(f, format, args...);
      std::fflush(f);
    }
  }

  uint32_t LoadU32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::byteswap(v);
  }
  void StoreU32(uint8_t *base, uint32_t addr, uint32_t value)
  {
    value = std::byteswap(value);
    std::memcpy(base + addr, &value, 4);
  }

  int64_t Now()
  {
    return clock::now().time_since_epoch().count();
  }
  bool Within(int64_t ticks, clock::duration time)
  {
    return ticks && clock::duration(Now() - ticks) <= time;
  }

  // Takes the pending request; false when there is none (or it is stale).
  bool TakeRequest()
  {
    int64_t request = g_request.exchange(0, std::memory_order_relaxed);
    return Within(request, kRequestLifetime);
  }

  // Each tick source owns its timer. The overlay reads its last published progress.
  struct EnterHold
  {
    int64_t press = 0;
    clock::time_point started{};
    std::atomic<float> progress{-1.0f};

    bool Tick(bool eligible)
    {
      if (ao2::menu::IsOpen())
        g_enter_press.store(0, std::memory_order_relaxed);
      int64_t current = eligible ? g_enter_press.load(std::memory_order_relaxed) : 0;
      if (!current)
      {
        press = 0;
        progress.store(eligible ? 0.0f : -1.0f, std::memory_order_relaxed);
        return false;
      }
      const auto now = clock::now();
      if (current != press)
      {
        press = current;
        started = now;
      }
      const auto elapsed = now - started;
      progress.store(std::min(1.0f, std::chrono::duration<float>(elapsed) / kSkipHold),
                     std::memory_order_relaxed);
      return elapsed >= kSkipHold &&
             g_enter_press.compare_exchange_strong(current, 0, std::memory_order_relaxed);
    }
  };

  EnterHold g_movie_hold, g_matinee_hold;

  // The runtime reports physical pads by ordinal, independently of keyboard
  // emulation and guest input polling (the movie may run on its own thread).
  uint32_t GamepadsHoldingB()
  {
    using ReadPads = uint32_t (*)(uint32_t *);
    static const auto read = reinterpret_cast<ReadPads>(
        GetProcAddress(GetModuleHandleW(L"rexruntime.dll"), "rex_input_pressed_pads"));
    uint32_t back = 0;
    if (read && g_window &&
        GetForegroundWindow() == static_cast<HWND>(g_window->GetNativeWindowHandle()))
      read(&back);
    return back;
  }

  // A pad that completed a skip must release B before it can skip again.
  std::atomic<uint32_t> g_pad_consumed{0};
  struct PadHold
  {
    uint32_t buttons = 0;
    clock::time_point started;
    std::atomic<float> progress{-1.0f};

    bool Tick(bool eligible, bool instant = false)
    {
      uint32_t held = 0;
      if (eligible || g_pad_consumed.load(std::memory_order_relaxed))
      {
        held = GamepadsHoldingB();
        held &= ~g_pad_consumed.fetch_and(held, std::memory_order_relaxed);
      }
      if (!eligible || !held || ao2::menu::IsOpen())
      {
        buttons = 0;
        progress.store(eligible && !instant ? 0.0f : -1.0f, std::memory_order_relaxed);
        return false;
      }

      const auto now = clock::now();
      buttons &= held;
      if (!buttons)
      {
        buttons = held;
        started = now;
      }
      const auto elapsed = now - started;
      const bool complete = instant || elapsed >= kSkipHold;
      progress.store(instant ? -1.0f : std::min(1.0f, std::chrono::duration<float>(elapsed) / kSkipHold),
                     std::memory_order_relaxed);
      if (complete)
        g_pad_consumed.fetch_or(held, std::memory_order_relaxed);
      return complete;
    }
  };

  PadHold g_movie_pad_hold, g_matinee_pad_hold;

  // The partner's skip (movies only).
  bool TakeRemote()
  {
    int64_t request = g_remote.exchange(0, std::memory_order_relaxed);
    return Within(request, kRemoteLifetime);
  }

  // Calls a guest function (r3..r5) on this thread; the context is restored
  // afterwards. The callee gets its own stack below `stack_top`.
  uint32_t CallGuest(PPCContext &ctx, uint8_t *base, uint32_t fn, uint32_t stack_top, uint64_t r3, uint64_t r4 = 0,
                     uint64_t r5 = 0)
  {
    PPCContext saved = ctx;
    ctx.r1.u64 = stack_top;
    ctx.r3.u64 = r3;
    ctx.r4.u64 = r4;
    ctx.r5.u64 = r5;
    rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
    uint32_t result = ctx.r3.u32;
    ctx = saved;
    return result;
  }

  // The first local player's controller (GEngine +820: the players; +64 controller).
  uint32_t LocalController(const uint8_t *base)
  {
    uint32_t engine = LoadU32(base, 0x837B7DF4);
    uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
    uint32_t player = players && int32_t(LoadU32(base, engine + 824)) > 0 ? LoadU32(base, players) : 0;
    uint32_t controller = player ? LoadU32(base, player + 64) : 0;
    return ao2::ue3::IsLive(base, controller) ? controller : 0;
  }

  uint32_t PlayingController(const uint8_t *base)
  {
    uint32_t controller = LocalController(base);
    return controller && LoadU32(base, controller + 528) ? controller : 0;
  }

  // Whether the movie the player shows may be ended now (rendering thread).
  // A level intro covers the loading of its level, and ended before the level
  // was there the game crashed (the movie's textures freed twice) or never
  // finished loading. The playlist's logos may end once they play. Any other
  // movie may end when a player that was not there at its start has spawned
  // (the level it covered is loaded), or - a movie inside a level - after
  // kMovieInLevelFrames.
  bool MovieMayEnd(const uint8_t *base, uint32_t player, uint32_t frame)
  {
    static uint32_t movie = 0, controller_at_start = 0;
    uint32_t bink = LoadU32(base, player + 88);
    if (bink != movie || frame <= 1)
    {
      movie = bink;
      controller_at_start = PlayingController(base);
    }
    if (frame < kMovieMinFrame)
    {
      return false;
    }
    if (int32_t(LoadU32(base, player + 152)) != -1)
    {
      return true;
    }
    uint32_t now = PlayingController(base);
    return now && (now != controller_at_start || frame >= kMovieInLevelFrames);
  }

  class KeyListener : public rex::ui::WindowInputListener, public rex::ui::WindowListener
  {
  public:
    void OnKeyDown(rex::ui::KeyEvent &e) override
    {
      if (e.virtual_key() == rex::ui::VirtualKey::kReturn && !e.prev_state() && g_window && g_window->HasFocus())
      {
        g_enter_press.store(Now(), std::memory_order_relaxed);
        if (g_startup_logo.load(std::memory_order_relaxed) && !ao2::menu::IsOpen())
          g_logo_press.store(Now(), std::memory_order_relaxed);
      }
    }

    void OnKeyUp(rex::ui::KeyEvent &e) override
    {
      if (e.virtual_key() == rex::ui::VirtualKey::kReturn)
        g_enter_press.store(0, std::memory_order_relaxed);
    }

    void OnLostFocus(rex::ui::UISetupEvent &) override
    {
      g_enter_press.store(0, std::memory_order_relaxed);
      g_logo_press.store(0, std::memory_order_relaxed);
    }
  };

  KeyListener g_listener;

  bool InImage(uint32_t addr)
  {
    return addr >= GameConstants::kImageBase && addr < GameConstants::kImageEnd - 64;
  }

  bool IsA(const uint8_t *base, uint32_t object, uint32_t cls)
  {
    // UObject::Class at +52, UStruct::SuperField at +60.
    uint32_t c = LoadU32(base, object + 52);
    for (int depth = 0; c && depth < 32; ++depth, c = LoadU32(base, c + 60))
    {
      if (c == cls)
      {
        return true;
      }
    }
    return false;
  }

  // The local player with a controller: the object whose FExec (+60) has
  // ULocalPlayer::Exec in its vtable.
  uint32_t FindLocalPlayer(const uint8_t *base)
  {
    static uint32_t exec_vtable = 0; // found once: the same for every local player
    uint32_t objects = LoadU32(base, kObjects);
    uint32_t count = LoadU32(base, kObjects + 4);
    for (uint32_t i = 0; objects && i < count; ++i)
    {
      uint32_t object = LoadU32(base, objects + i * 4);
      if (!object)
      {
        continue;
      }
      uint32_t vtable = LoadU32(base, object + 60);
      if (exec_vtable ? vtable != exec_vtable : !InImage(vtable))
      {
        continue;
      }
      if (!exec_vtable)
      {
        bool found = false;
        for (uint32_t slot = 0; slot < 4 && !found; ++slot)
        {
          found = LoadU32(base, vtable + slot * 4) == kLocalPlayerExec;
        }
        if (!found)
        {
          continue;
        }
        exec_vtable = vtable;
      }
      if (LoadU32(base, object + 64)) // the player's controller (the class default object has none)
      {
        return object;
      }
    }
    return 0;
  }

  bool CanAdvanceMatinee(const uint8_t *base, uint32_t matinee)
  {
    constexpr uint32_t kPlaybackMask = kInterpPlaying | kInterpPaused | kInterpLooping | kInterpReverse;
    return (LoadU32(base, matinee + kInterpFlags) & kPlaybackMask) == kInterpPlaying &&
           std::bit_cast<float>(LoadU32(base, matinee + kInterpRate)) > 0.0f;
  }

  // Ends the playing in-engine cinematic. Game thread.
  void SkipMatinee(PPCContext &ctx, uint8_t *base, bool cinematic_mode)
  {
    if (ao2::coop::InNetworkGame(base))
    {
      Logf("matinee: left alone in a network game\n");
      return;
    }
    // Below the caller's frame and its red zone; scratch memory goes between
    // this and the caller's stack pointer.
    uint32_t top = (ctx.r1.u32 - 1024) & ~15u;
    uint32_t cls = LoadU32(base, kInterpClass);
    if (!cls)
    {
      CallGuest(ctx, base, kInterpIterator, top, top + 768);
      cls = LoadU32(base, kInterpClass);
    }
    uint32_t objects = LoadU32(base, kObjects);
    uint32_t count = LoadU32(base, kObjects + 4);

    // Mark the playing matinees skippable for the command.
    std::vector<uint32_t> marked;
    std::vector<uint32_t> directed;
    uint32_t playing = 0;
    for (uint32_t i = 0; cls && objects && i < count; ++i)
    {
      uint32_t object = LoadU32(base, objects + i * 4);
      if (!object || !IsA(base, object, cls))
      {
        continue;
      }
      uint32_t flags = LoadU32(base, object + kInterpFlags);
      if (!CanAdvanceMatinee(base, object))
      {
        continue;
      }
      if (ao2::skip::HasDirector(base, object))
        directed.push_back(object);
      else if (!cinematic_mode)
        continue;
      ++playing;
      if (cinematic_mode && !(flags & kInterpSkippable))
      {
        StoreU32(base, object + kInterpFlags, flags | kInterpSkippable);
        marked.push_back(object);
      }
    }
    if (!playing)
    {
      Logf("matinee: none playing\n");
      return;
    }
    // The jump to the end leaves out the event keys of the matinee's event
    // tracks (InterpTrackEvent) between here and its end unless a track has
    // bFireEventsWhenJumpingForwards, and no track of the game has it. Those
    // events drive the level's Kismet: streaming the next part of the level
    // in and the old one out (01_00 JB_gear: Str_Unload_Streets1,
    // Str_Load_Streets3), swapping and unhiding meshes, ... Without them the
    // level after the cutscene misses whole parts. So the tracks fire their
    // events on the jump, as if the matinee had played through.
    std::vector<uint32_t> firing;
    int32_t jump_offset = -1;
    uint32_t jump_mask = 0;
    uint32_t event_cls = ao2::ue3::FindClass(base, "InterpTrackEvent");
    if (REXCVAR_GET(ao2_skip_fires_events) && event_cls &&
        ao2::ue3::BoolProperty(base, "InterpTrackEvent", "bFireEventsWhenJumpingForwards", jump_offset, jump_mask))
    {
      for (uint32_t i = 0; objects && i < count; ++i)
      {
        uint32_t object = LoadU32(base, objects + i * 4);
        if (!object || !IsA(base, object, event_cls))
        {
          continue;
        }
        uint32_t flags = LoadU32(base, object + jump_offset);
        if (!(flags & jump_mask))
        {
          StoreU32(base, object + jump_offset, flags | jump_mask);
          firing.push_back(object);
        }
      }
    }
    uint32_t local_player = cinematic_mode ? FindLocalPlayer(base) : 0;
    uint32_t handled = 0;
    if (local_player)
    {
      // The command text (TCHAR is char in this build) in scratch memory
      // above the callee's stack.
      static const char kCommand[] = "CANCELMATINEE";
      uint32_t text = top + 512;
      std::memcpy(base + text, kCommand, sizeof(kCommand));
      handled = CallGuest(ctx, base, kLocalPlayerExec, top, local_player + 60, text, 0);
    }
    // CANCELMATINEE requires cinematic mode and a group bound to the local
    // player. Some scripted cameras play without either. Advance only
    // directed sequences the command has left short of their end.
    for (uint32_t object : directed)
    {
      if (!ao2::ue3::IsLive(base, object) || !CanAdvanceMatinee(base, object))
        continue;
      const uint32_t data = LoadU32(base, object + kInterpData);
      if (!ao2::ue3::IsLive(base, data))
        continue;
      const float end = std::bit_cast<float>(LoadU32(base, data + kInterpLength)) - kEndLead;
      const float current = std::bit_cast<float>(LoadU32(base, object + kInterpPosition));
      if (!std::isfinite(end) || !(end > current && current >= 0.0f))
        continue;
      PPCContext jump = ctx;
      jump.f1.f64 = end;
      CallGuest(jump, base, kSetInterpPosition, top, object, 0, 1);
      Logf("matinee: advanced camera sequence %08X from %.2f to %.2f\n", object, current, end);
    }
    for (uint32_t object : marked)
    {
      if (ao2::ue3::IsLive(base, object))
        StoreU32(base, object + kInterpFlags, LoadU32(base, object + kInterpFlags) & ~kInterpSkippable);
    }
    for (uint32_t object : firing)
    {
      if (ao2::ue3::IsLive(base, object))
        StoreU32(base, object + jump_offset, LoadU32(base, object + jump_offset) & ~jump_mask);
    }
    uint32_t still_playing = 0;
    for (uint32_t i = 0; cls && objects && i < count; ++i)
    {
      uint32_t object = LoadU32(base, objects + i * 4);
      if (object && IsA(base, object, cls) && (LoadU32(base, object + kInterpFlags) & kInterpPlaying))
      {
        ++still_playing;
      }
    }
    Logf("matinee: local player=%08X controller=%08X playing=%u (marked skippable %zu, event tracks %zu) exec=%u -> still playing %u\n",
         local_player, local_player ? LoadU32(base, local_player + 64) : 0, playing, marked.size(), firing.size(), handled,
         still_playing);
  }
} // namespace

namespace ao2::skip
{
  void Attach(rex::ui::Window *window)
  {
    if (!window || g_window)
    {
      return;
    }
    g_window = window;
    // Above the input drivers (0), below the ImGui overlays (64).
    window->AddInputListener(&g_listener, 33);
    window->AddListener(&g_listener);
  }

  void Request()
  {
    g_request.store(Now(), std::memory_order_relaxed);
  }

  void MovieOpened(uint32_t player, uint32_t bink, std::string_view name)
  {
    const uint64_t movie = bink ? (uint64_t{player} << 32) | bink : 0;
    const bool logo = name == "esrblogo" || name == "ea_ao2_logo";
    const bool story_intro = name == "00_intro_final" || name == "00_intro_final_fra";
    g_logo_press.store(0, std::memory_order_relaxed);
    g_startup_logo.store(logo ? movie : 0, std::memory_order_relaxed);
    g_story_intro.store(story_intro ? movie : 0, std::memory_order_relaxed);
  }

  void RemoteRequest(uint32_t frame)
  {
    auto *runtime = rex::Runtime::instance();
    const uint8_t *base = runtime ? runtime->virtual_membase() : nullptr;
    if (!base || !ao2::coop::InNetworkGame(base))
    {
      return;
    }
    uint32_t mine = ao2::coop::SyncFrame(base);
    uint32_t apart = mine > frame ? mine - frame : frame - mine;
    Logf("movie: a player skipped on frame %u, this game is on %u%s\n", frame, mine,
         apart <= kRemoteFrames ? "" : " (not the partner)");
    if (apart <= kRemoteFrames)
    {
      g_remote.store(Now(), std::memory_order_relaxed);
    }
  }
} // namespace ao2::skip

// Movie player tick (rendering thread): r3 = player; returns 0 when the
// movie ended.
extern "C" REX_FUNC(__imp__sub_82BF3EA8);
extern "C" REX_FUNC(sub_82BF3EA8)
{
  uint32_t player = ctx.r3.u32;
  uint32_t bink = player ? LoadU32(base, player + 88) : 0;
  static uint32_t hold_movie = 0;
  if (bink != hold_movie || !Within(g_movie_ticked.load(std::memory_order_relaxed), kMovieActive))
  {
    hold_movie = bink;
    g_movie_hold.press = 0;
    g_movie_pad_hold.buttons = 0;
  }
  if (bink)
  {
    bool looping = (LoadU32(base, player + 64) & kMovieLooping) != 0;
    if (!looping)
    {
      g_movie_playing.store(Now(), std::memory_order_relaxed);
    }
    // Automatic: the startup logos (the player's playlist), or every movie.
    bool automatic = !looping && LoadU32(base, bink + 12) < LoadU32(base, bink + 8) &&
                     (REXCVAR_GET(ao2_auto_skip_cutscenes) ||
                      (REXCVAR_GET(ao2_skip_startup_movies) && int32_t(LoadU32(base, player + 152)) != -1));
    const uint32_t frame = LoadU32(base, bink + 12);
    const uint32_t frames = LoadU32(base, bink + 8);
    const uint64_t movie = (uint64_t{player} << 32) | bink;
    const bool logo = g_startup_logo.load(std::memory_order_relaxed) == movie;
    const bool story_intro = g_story_intro.load(std::memory_order_relaxed) == movie;
    const bool movie_ready = MovieMayEnd(base, player, frame);
    const bool started = movie_ready || ((logo || story_intro) && frame >= kMovieMinFrame);
    const bool eligible = started && !looping && frame < frames;
    bool enter = g_movie_hold.Tick(eligible && !logo);
    if (eligible && logo)
    {
      enter = Within(g_logo_press.exchange(0, std::memory_order_relaxed), kRequestLifetime) && !ao2::menu::IsOpen();
      if (enter)
        g_enter_press.store(0, std::memory_order_relaxed);
    }
    const bool gamepad_b = g_movie_pad_hold.Tick(eligible, logo);
    g_movie_ticked.store(Now(), std::memory_order_relaxed);
    bool local = eligible && (TakeRequest() || enter || gamepad_b || automatic);
    // The partner's skip stays for the movie that is not the loading screen.
    bool remote = started && !local && !looping && frame < frames &&
                  g_remote.load(std::memory_order_relaxed) && TakeRemote();
    if (local || remote)
    {
      Logf("movie: player=%08X frame %u/%u index %d/%d%s%s\n", player, frame, frames,
           int32_t(LoadU32(base, player + 152)), int32_t(LoadU32(base, player + 144)),
           looping ? " looping: left alone" : " -> ended", remote ? " (the partner skipped)" : "");
      if (!looping && frame < frames)
      {
        g_movie_hold.Tick(false);
        g_movie_pad_hold.Tick(false);
        StoreU32(base, bink + 8, frame);
        if (local && ao2::coop::InNetworkGame(base))
        {
          ao2::invite::SendSkip(ao2::coop::SyncFrame(base));
        }
      }
    }
  }
  __imp__sub_82BF3EA8(ctx, base);
}

namespace ao2::skip
{
  // The local player's controller is in cinematic mode (an in-engine
  // cinematic plays).
  bool InCinematicMode(uint8_t *base)
  {
    const uint32_t controller = LocalController(base);
    return controller && (LoadU32(base, controller + 544) & 0x80);
  }

  // The object in GObjObjects slot `slot` if it is a playing matinee, else 0.
  // While a level loads or unloads, objects in the list may sit in freed
  // memory: a fault reading one is a no.
  uint32_t PlayingMatineeAt(const uint8_t *base, uint32_t slot, uint32_t cls)
  {
    __try
    {
      uint32_t object = LoadU32(base, slot);
      return object && IsA(base, object, cls) && (LoadU32(base, object + kInterpFlags) & kInterpPlaying) ? object
                                                                                                         : 0;
    }
    __except (1 /* EXCEPTION_EXECUTE_HANDLER */)
    {
      return 0;
    }
  }

  // Matinees (USeqAct_Interp) playing now. Only reads game memory: it runs
  // a few times a second, also while a level loads (calling the game's
  // iterator then crashed the game).
  std::vector<uint32_t> PlayingMatinees(uint8_t *base)
  {
    uint32_t cls = LoadU32(base, kInterpClass);
    if (!cls)
    {
      cls = ao2::ue3::FindClass(base, "SeqAct_Interp");
    }
    uint32_t objects = LoadU32(base, kObjects);
    uint32_t count = LoadU32(base, kObjects + 4);
    std::vector<uint32_t> playing;
    for (uint32_t i = 0; cls && objects && i < count; ++i)
    {
      if (uint32_t object = PlayingMatineeAt(base, objects + i * 4, cls))
      {
        playing.push_back(object);
      }
    }
    return playing;
  }

  // "Name (in Outer)" of a matinee for the log.
  std::string MatineeName(const uint8_t *base, uint32_t object)
  {
    uint32_t outer = LoadU32(base, object + 40);
    return ao2::ue3::ObjectName(base, object) + " (in " + (outer ? ao2::ue3::ObjectName(base, outer) : "?") + ")";
  }

  bool HasDirector(const uint8_t *base, uint32_t matinee)
  {
    static int32_t group_instances = -1;
    static uint32_t director_class = 0;
    if (group_instances < 0)
      group_instances = ao2::ue3::PropertyOffset(base, "SeqAct_Interp", "GroupInst");
    if (!director_class)
      director_class = ao2::ue3::FindClass(base, "InterpGroupInstDirector");
    if (group_instances < 0 || !director_class || !ao2::ue3::IsLive(base, matinee))
      return false;

    __try
    {
      const uint32_t array = matinee + uint32_t(group_instances);
      const uint32_t data = LoadU32(base, array);
      const uint32_t count = LoadU32(base, array + 4);
      if (!data || count > 1024)
        return false;

      for (uint32_t i = 0; i < count; ++i)
      {
        const uint32_t group = LoadU32(base, data + i * 4);
        if (ao2::ue3::IsLive(base, group) && ao2::ue3::IsA(base, group, director_class))
          return true;
      }
    }
    __except (1 /* EXCEPTION_EXECUTE_HANDLER */)
    {
      return false;
    }
    return false;
  }

  void GameThreadTick(PPCContext &ctx, uint8_t *base)
  {
    // Cutscene state changes in the log: test scripts stop recording at the
    // end of a cutscene (record.py / blinkcatch.py --until-cutscene-end).
    // The names are taken at the start: an ended matinee's level may be gone.
    //
    // A pass over every object (GObjObjects: a cache miss each) took ~10 ms
    // four times a second on the game thread: it goes in slices of
    // kMatineeSlice objects a tick now, a new pass 250 ms after the last one
    // ended (a matinee is seen ~0.1 s later at most).
    constexpr uint32_t kMatineeSlice = 16384;
    static clock::time_point next_check{};
    static std::vector<std::pair<uint32_t, std::string>> matinees;
    static std::vector<uint32_t> pass_found;
    static uint32_t pass_at = 0;
    static bool pass_running = false;
    if (!pass_running && clock::now() >= next_check)
    {
      pass_running = true;
      pass_at = 0;
      pass_found.clear();
    }
    bool pass_done = false;
    if (pass_running)
    {
      uint32_t cls = LoadU32(base, kInterpClass);
      if (!cls)
      {
        cls = ao2::ue3::FindClass(base, "SeqAct_Interp");
      }
      uint32_t objects = LoadU32(base, kObjects);
      uint32_t count = LoadU32(base, kObjects + 4);
      uint32_t end = std::min(count, pass_at + kMatineeSlice);
      for (; cls && objects && pass_at < end; ++pass_at)
      {
        if (uint32_t object = PlayingMatineeAt(base, objects + pass_at * 4, cls))
        {
          pass_found.push_back(object);
        }
      }
      if (!cls || !objects || pass_at >= count)
      {
        pass_running = false;
        pass_done = true;
        next_check = clock::now() + std::chrono::milliseconds(250);
      }
    }
    if (pass_done)
    {
      std::vector<uint32_t> now_matinees = std::move(pass_found);
      pass_found.clear();
      for (uint32_t m : now_matinees)
      {
        if (std::find_if(matinees.begin(), matinees.end(), [&](const auto &e) { return e.first == m; }) ==
            matinees.end())
        {
          matinees.emplace_back(m, MatineeName(base, m));
          Logf("cinematic: matinee start %08X %s\n", m, matinees.back().second.c_str());
          if (matinees.back().second.ends_with("(in Main_Sequence)"))
          {
            g_story_started.store(Now(), std::memory_order_relaxed);
          }
        }
      }
      std::erase_if(matinees, [&](const auto &e) {
        if (std::find(now_matinees.begin(), now_matinees.end(), e.first) != now_matinees.end())
        {
          return false;
        }
        Logf("cinematic: matinee end %08X %s\n", e.first, e.second.c_str());
        return true;
      });
      g_any_matinee.store(!matinees.empty(), std::memory_order_relaxed);
      bool directed = false;
      g_advanceable_matinee = false;
      g_advanceable_camera = false;
      for (uint32_t matinee : now_matinees)
      {
        if (!ao2::ue3::IsLive(base, matinee))
          continue;
        const bool camera = HasDirector(base, matinee);
        const bool advanceable = CanAdvanceMatinee(base, matinee);
        directed |= camera;
        g_advanceable_matinee |= advanceable;
        g_advanceable_camera |= camera && advanceable;
      }
      g_directed_matinee.store(directed, std::memory_order_relaxed);
      g_story_matinee.store(std::any_of(matinees.begin(), matinees.end(), [](const auto &e) {
                              return e.second.ends_with("(in Main_Sequence)");
                            }),
                            std::memory_order_relaxed);
    }
    const bool movie_active = Within(g_movie_ticked.load(std::memory_order_relaxed), kMovieActive);
    const bool cinematic_mode = !movie_active && InCinematicMode(base);
    const bool matinee_eligible = !movie_active && !ao2::coop::InNetworkGame(base) &&
                                  ((cinematic_mode && g_advanceable_matinee) || g_advanceable_camera);
    const bool enter = g_matinee_hold.Tick(matinee_eligible);
    const bool gamepad_b = g_matinee_pad_hold.Tick(matinee_eligible);
    if (matinee_eligible && ((g_request.load(std::memory_order_relaxed) && TakeRequest()) || enter || gamepad_b))
    {
      SkipMatinee(ctx, base, cinematic_mode);
      return;
    }
    static clock::time_point next_auto{};
    if (!matinee_eligible || !REXCVAR_GET(ao2_auto_skip_cutscenes) || clock::now() < next_auto)
    {
      return;
    }
    next_auto = clock::now() + std::chrono::seconds(1);
    SkipMatinee(ctx, base, cinematic_mode);
  }

  bool MoviePlaying()
  {
    return Within(g_movie_playing.load(std::memory_order_relaxed), kMovieActive);
  }

  SkipProgress PromptProgress()
  {
    const bool movie_active = Within(g_movie_ticked.load(std::memory_order_relaxed), kMovieActive);
    const auto &hold = movie_active ? g_movie_hold : g_matinee_hold;
    const auto &pad = movie_active ? g_movie_pad_hold : g_matinee_pad_hold;
    const float progress = hold.progress.load(std::memory_order_relaxed);
    return {progress > 0.0f && !g_enter_press.load(std::memory_order_relaxed) ? 0.0f : progress,
            pad.progress.load(std::memory_order_relaxed)};
  }

  bool MatineePlaying()
  {
    return g_any_matinee.load(std::memory_order_relaxed);
  }

  bool DirectedMatineePlaying()
  {
    return g_directed_matinee.load(std::memory_order_relaxed);
  }

  bool StoryMatineePlaying()
  {
    return g_story_matinee.load(std::memory_order_relaxed) &&
           Within(g_story_started.load(std::memory_order_relaxed), kStoryMatineeTime);
  }
} // namespace ao2::skip
