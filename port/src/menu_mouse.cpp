// menu_mouse.cpp - The mouse in the game's menus.
//
// The 40th Day's menus are Scaleform GFx 2.x movies (UE3 GFxUI: a GFxMovie
// object per screen, e.g. AO3Screens.F01_MainMenu), not the UIScenes of the
// first game. Scaleform has the mouse built in - the movies' buttons take
// rollovers and clicks - but on the console the movie roots are made with no
// mouse cursor (GFxMovieRoot +2488, the mouse count, 0), so every mouse event
// is dropped. Here, while a menu is up:
//  - the SDK driver lets the cursor go (rex_input_set_mouse_look(0): shown,
//    not captured);
//  - each movie root gets one mouse, and the cursor (in the movie's
//    viewport) goes to it as GFx mouse moves through GFxMovieView::HandleEvent
//    (vtable +140, sub_832071F0); the left button does not (Scaleform took a
//    held button over a text field as a text selection);
//  - the movies' own ActionScript has no mouse handlers (onRollOver, onPress)
//    though: the item under the cursor is highlighted here and a left click
//    on it is A (see "The items");
//  - the right button and Esc are B (back); Esc elsewhere stays Start (the
//    pause menu).
// The presses go into the pad state of the player with the keyboard
// (XInputGetState hook, input_script.cpp), on the game thread, where the
// movies also take the pad's input.
//
// GFxMovie (UObject) +68 pMovie: the native FGFxMovie (+0x14 / +0x18 its
// viewport size, +0x34 the GFxMovieView). GFxMouseEvent: Type (1 move, 2
// down, 3 up), x +8, y +12 (viewport pixels), ScrollDelta +16, Button +20,
// MouseIndex +24.
#include "menu_mouse.h"

#include "aspect_ratio.h"
#include "game_language.h"
#include "gfx_script.h"
#include "guest_call.h"
#include "keyboard_prompts.h"
#include "log_files.h"
#include "menu_settings.h"
#include "mouse_aim.h"
#include "mp_launch.h"
#include "mp_mode.h"
#include "port_dialog.h"
#include "split_join.h"
#include "subtitles.h"
#include "perf_host.h"
#include "ue3_reflect.h"

#include <windows.h>
#include <utility>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(ao2_menu_mouse, true, "Input",
                    "The mouse in the menus: the cursor is shown, the menus take it as Scaleform's mouse, the "
                    "right button goes back");
REXCVAR_DEFINE_BOOL(ao2_game_popups, true, "Input",
                    "The main menu's Versus and exit items ask with the game's own popups (false: with the port's "
                    "window)");
REXCVAR_DEFINE_BOOL(ao2_menu_mouse_debug, false, "Debug", "Log the menus the mouse sees to menu_mouse.log");
REXCVAR_DEFINE_STRING(ao2_menu_mouse_test_file, "", "Debug",
                      "Testing: a file whose \"x y clicks [wheel [held]]\" (picture pixels, a click counter, a "
                      "wheel counter: + down, 1 to hold the left button) is the cursor, its left clicks and "
                      "wheel in the menus instead of the mouse");
REXCVAR_DEFINE_STRING(ao2_menu_mouse_probe_file, "", "Debug",
                      "Testing: a file of ActionScript paths read in the top menu movie (\"call path n...\" "
                      "invokes), the answers logged to menu_mouse.log");

namespace
{
  using ao2::guest::LoadU32;
  using ao2::guest::StoreU32;

  constexpr uint32_t kMoviePlayer = 68;      // GFxMovie.pMovie: FGFxMovie
  constexpr uint32_t kScreenName = 120;      // GFxMovie.ScreenName (FString)
  constexpr uint32_t kMovieType = 146;       // GFxMovie.AO3MovieType (byte)
  constexpr uint32_t kPlayerView = 0x34;     // FGFxMovie: GFxMovieView
  constexpr uint32_t kRootVtable = 0x8220F8A0; // GFxMovieRoot
  constexpr uint32_t kHandleEvent = 140;     // GFxMovieView vtable: HandleEvent(const GFxEvent &)
  constexpr uint32_t kViewportLeft = 0x40;  // GFxMovieRoot::GViewport.Left
  constexpr uint32_t kViewportTop = 0x44;   // GFxMovieRoot::GViewport.Top
  constexpr uint32_t kViewportWidth = 0x48;
  constexpr uint32_t kViewportHeight = 0x4C;
  constexpr uint32_t kMouseCount = 2488;     // GFxMovieRoot: mice taken

  constexpr uint32_t kEventMouseMove = 1; // (2 down, 3 up: not sent, see Tick)

  constexpr uint16_t kButtonStart = 0x0010;
  constexpr uint16_t kButtonA = 0x1000;
  constexpr uint16_t kButtonB = 0x2000;

  FILE *Log()
  {
    static FILE *f = ao2::OpenLogFile("menu_mouse.log");
    return f;
  }

  template <typename... Args>
  void Logf(const char *format, Args... args)
  {
    if (!REXCVAR_GET(ao2_menu_mouse_debug))
    {
      return;
    }
    if (FILE *f = Log())
    {
      std::fprintf(f, format, args...);
      std::fflush(f);
    }
  }

  void StoreF32(uint8_t *base, uint32_t addr, float v) { StoreU32(base, addr, std::bit_cast<uint32_t>(v)); }

  rex::ui::Window *g_window = nullptr;

  // The thread of the engine's main loop: the movies advance and draw there.
  std::atomic<std::thread::id> g_game_thread{};

  // --- The movies -----------------------------------------------------------

  struct Movie
  {
    uint32_t object; // GFxMovie
    uint32_t view;   // GFxMovieView
    float width, height;
    std::string name;
    uint8_t type;
  };

  std::string ScreenName(const uint8_t *base, uint32_t movie)
  {
    uint32_t data = LoadU32(base, movie + kScreenName);
    uint32_t count = LoadU32(base, movie + kScreenName + 4);
    std::string s;
    for (uint32_t i = 0; data && i + 1 < count && i < 128; ++i)
    {
      s += char(base[data + i]);
    }
    return s;
  }

  // The GFxMovie objects, found again every half second (screens come and go).
  const std::vector<uint32_t> &MovieObjects(const uint8_t *base)
  {
    static std::vector<uint32_t> movies;
    static uint32_t next_search = 0;
    static uint32_t movie_class = 0;
    uint32_t now = GetTickCount();
    if (int32_t(now - next_search) < 0)
    {
      return movies;
    }
    next_search = now + 500;
    movies.clear();
    if (!movie_class)
    {
      movie_class = ao2::ue3::FindClass(base, "GFxMovie");
    }
    uint32_t count = movie_class ? ao2::ue3::ObjectCount(base) : 0;
    for (uint32_t i = 0; i < count; ++i)
    {
      uint32_t o = ao2::ue3::ObjectAt(base, i);
      if (o && LoadU32(base, o + 52) == movie_class)
      {
        movies.push_back(o);
      }
    }
    return movies;
  }

  // The movies playing now (a view of their own).
  std::vector<Movie> Movies(const uint8_t *base)
  {
    std::vector<Movie> out;
    for (uint32_t o : MovieObjects(base))
    {
      if (!ao2::ue3::IsLive(base, o))
      {
        continue;
      }
      // A movie being torn down (leaving the weapon customization) can be
      // live with a stale player pointer (5 was seen): reading through it
      // crashed.
      uint32_t player = LoadU32(base, o + kMoviePlayer);
      if (player < 0x10000 || player >= 0x90000000 || (player & 3))
      {
        continue;
      }
      uint32_t view = LoadU32(base, player + kPlayerView);
      if (!view || (view & 3) || LoadU32(base, view) != kRootVtable)
      {
        continue;
      }
      Movie m;
      m.object = o;
      m.view = view;
      // Cursor coordinates are normalized to the presented frame.
      // SendMouse subtracts the GFx viewport's origin from those pixels.
      m.width = float(ao2::aspect::GuestWidth());
      m.height = float(ao2::aspect::GuestHeight());
      m.name = ScreenName(base, o);
      m.type = base[o + kMovieType];
      out.push_back(m);
    }
    return out;
  }

  // AO3MovieType of the menu screens (AO3Screens.F00_TitleScreen,
  // F01_MainMenu, F03_Options...); 2 is the transitions between them, the
  // HUD is another.
  constexpr uint8_t kMovieTypeScreen = 1;
  constexpr std::string_view kStandardPopup = "GFxResources.P01_StdPopup";
  constexpr std::string_view kMoralityChoice = "AO3InGameScreens.G15_MoralityChoice";

  // A menu is up: a movie that takes the mouse.
  bool IsMenu(const Movie &m)
  {
    return m.type == kMovieTypeScreen || m.name == kStandardPopup || m.name == kMoralityChoice;
  }

  const Movie *TopMenu(const std::vector<Movie> &movies)
  {
    const Movie *top = nullptr;
    for (const Movie &m : movies)
    {
      if (m.name == kStandardPopup)
        return &m;
      if (IsMenu(m))
        top = &m;
    }
    return top;
  }

  struct MenuViewport
  {
    int32_t left = 0, top = 0;
    uint32_t width = 0, height = 0;

    bool operator==(const MenuViewport &) const = default;
    bool Contains(float x, float y) const
    {
      return x >= left && y >= top && x - left < width && y - top < height;
    }
  };

  MenuViewport ReadMenuViewport(const uint8_t *base, uint32_t view)
  {
    return {int32_t(LoadU32(base, view + kViewportLeft)), int32_t(LoadU32(base, view + kViewportTop)),
            LoadU32(base, view + kViewportWidth), LoadU32(base, view + kViewportHeight)};
  }

  void SendMouse(PPCContext &ctx, uint8_t *base, const Movie &m, uint32_t type, float x, float y)
  {
    if (LoadU32(base, m.view + kMouseCount) == 0)
    {
      StoreU32(base, m.view + kMouseCount, 1);
    }
    uint32_t stack = ao2::guest::ScratchStack(ctx);
    uint32_t event = stack + 512;
    std::memset(base + event, 0, 32);
    StoreU32(base, event, type);
    // HandleEvent maps viewport-local pixels to the stage. Scaleform adds
    // the viewport origin only to the render transform (sub_83206B18).
    StoreF32(base, event + 8, x - float(int32_t(LoadU32(base, m.view + kViewportLeft))));
    StoreF32(base, event + 12, y - float(int32_t(LoadU32(base, m.view + kViewportTop))));
    uint32_t handle_event = LoadU32(base, LoadU32(base, m.view) + kHandleEvent);
    ao2::guest::Call(ctx, base, handle_event, stack, m.view, event);
  }

  // --- ActionScript ---------------------------------------------------------

  using namespace ao2::gfx;

  // ao2_menu_mouse_probe_file: each line a path read with GetVariable (or
  // "call path n..." invoked), the answers logged; read when it changes.
  void Probe(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    static std::string path = REXCVAR_GET(ao2_menu_mouse_probe_file);
    static std::string last;
    static uint32_t next_read = 0;
    if (path.empty() || int32_t(GetTickCount() - next_read) < 0)
    {
      return;
    }
    next_read = GetTickCount() + 300;
    std::string text;
    if (FILE *f = std::fopen(path.c_str(), "r"))
    {
      char buf[4096];
      size_t n = std::fread(buf, 1, sizeof(buf), f);
      text.assign(buf, n);
      std::fclose(f);
    }
    if (text == last)
    {
      return;
    }
    last = text;
    size_t at = 0;
    while (at < text.size())
    {
      size_t end = text.find('\n', at);
      std::string line = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
      at = end == std::string::npos ? text.size() : end + 1;
      while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
      {
        line.pop_back();
      }
      if (line.empty())
      {
        continue;
      }
      if (line.rfind("set ", 0) == 0)
      {
        // "set path value": a number, true / false, or a string.
        std::string rest = line.substr(4);
        size_t space = rest.find(' ');
        std::string target = rest.substr(0, space), word = space == std::string::npos ? "" : rest.substr(space + 1);
        char *end = nullptr;
        double n = std::strtod(word.c_str(), &end);
        bool ok = word == "true" || word == "false" ? SetBool(ctx, base, view, target, word == "true")
                  : !word.empty() && *end == 0      ? SetNumber(ctx, base, view, target, n)
                                                    : SetString(ctx, base, view, target, word);
        Logf("probe %s = %s\n", line.c_str(), ok ? "set" : "failed");
        continue;
      }
      if (line.rfind("call ", 0) == 0)
      {
        std::string rest = line.substr(5);
        size_t space = rest.find(' ');
        std::string method = rest.substr(0, space);
        // Numbers, or strings for any word that is not one.
        std::vector<std::string> words;
        while (space != std::string::npos)
        {
          size_t next = rest.find(' ', space + 1);
          words.push_back(rest.substr(space + 1, next - space - 1));
          space = next;
        }
        std::vector<Arg> args;
        for (const std::string &w : words)
        {
          char *end = nullptr;
          long n = std::strtol(w.c_str(), &end, 10);
          args.push_back(!w.empty() && *end == 0 ? Arg(int32_t(n)) : Arg(w.c_str()));
        }
        Value v = args.size() == 0   ? Invoke(ctx, base, view, method, {})
                  : args.size() == 1 ? Invoke(ctx, base, view, method, {args[0]})
                  : args.size() == 2 ? Invoke(ctx, base, view, method, {args[0], args[1]})
                                     : Invoke(ctx, base, view, method, {args[0], args[1], args[2]});
        Logf("probe %s = %s\n", line.c_str(), Describe(v).c_str());
      }
      else
      {
        Logf("probe %s = %s / %s\n", line.c_str(), Describe(GetVariable(ctx, base, view, line)).c_str(),
             Describe(GetVariable(ctx, base, view, line, kTypeString)).c_str());
      }
    }
  }

  // --- The items ------------------------------------------------------------

  // The screens (AS2 TeaScreen, _root.screen) keep their items in
  // TeaHighlightGroups: <group>.mControls[i] are TeaControls, their clips at
  // .mView.mClip. The pad moves the highlight through them
  // (highlightNextControl: enabled, visible ones) and A triggers the one
  // highlighted (<group>.current()). The movies have no mouse handlers, so
  // the item under the cursor is highlighted here the way the screen's pad
  // handler does it, and a left click on it presses the pad button that
  // triggers it (A; the arrows of a scroll list are up / down).
  //  - most screens: one group, mHighlightGroup; the highlighted item's index
  //    also in mCurrentSelection;
  //  - F13_Save: the memory slots (mSlotsHighlightGroup, mState 0) or the
  //    options of the slot (mOptionsHighlightGroup), the slot shown by
  //    UpdateSaveSlotMovie;
  //  - F12_Appearance (masks): modes (mCurrentMode 0 the lists, 1 the
  //    presets, 2 the custom masks); the presets are a scroll list of rows of
  //    five (mPresetsHighlightGroup, kNumPresetScrollListRows rows shown,
  //    their clips reused as it scrolls: getClipIndexForSpotIndex).
  //  - F15_CharacterSelection: see CharacterTarget;
  //  - G01_WeaponCustomization (the shop): see ShopTarget;
  //  - every screen: the button prompts at the bottom (HelpbarTarget).
  // Other screens (video settings, chapter selection, the lobby...) have
  // only the prompts.
  constexpr int kNoItems = -2; // the screen has no items this knows

  constexpr uint16_t kButtonUp = 0x0001, kButtonDown = 0x0002, kButtonLeft = 0x0004, kButtonRight = 0x0008;
  constexpr uint16_t kButtonX = 0x4000, kButtonY = 0x8000;

  const std::string kScreen = "_root.screen";

  bool HitTest(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &clip, int32_t x, int32_t y)
  {
    return IsTrue(Invoke(ctx, base, view, clip + ".hitTest", {x, y, 1}));
  }

  std::string Control(const std::string &group, int i) { return group + ".mControls." + std::to_string(i); }

  // The item of a group under (x, y) on the stage: -1 for none, kNoItems
  // without the group.
  int GroupItemAt(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &group, int32_t x, int32_t y)
  {
    Value count = GetVariable(ctx, base, view, group + ".mControls.length");
    if (count.type != kTypeNumber)
    {
      return kNoItems;
    }
    // The main menu's options items: by their text (their shapes reach over
    // their neighbours).
    int options = ao2::menusettings::OptionsItemAt(ctx, base, view, group, x, y);
    if (options != ao2::menusettings::kNotOptionsItems)
    {
      return options >= 0 && options < 1000 ? options : -1;
    }
    int hit = -1;
    int n = std::clamp(int(count.n), 0, 64);
    for (int i = 0; i < n; ++i)
    {
      // Shape hits; where two items' shapes overlap the later one (lower on
      // the screen) wins.
      const std::string clip = Control(group, i) + ".mView.mClip";
      if (HitTest(ctx, base, view, clip, x, y) &&
          IsTrue(Invoke(ctx, base, view, Control(group, i) + ".isEnabled", {})) &&
          IsTrue(Invoke(ctx, base, view, Control(group, i) + ".isVisible", {})))
      {
        hit = i;
      }
    }
    return hit;
  }

  // Its "Highlighted" state makes the group highlight it.
  void HighlightControl(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &group, int i)
  {
    Invoke(ctx, base, view, Control(group, i) + ".setState", {"Highlighted", 1});
  }

  // An item's label: the text_txt of the clip itself or of a sprite on one of
  // the first depths of the clip or of its "moveable" ("" if none).
  std::string ItemLabel(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &clip)
  {
    Value own = GetVariable(ctx, base, view, clip + ".text_txt.text", kTypeString);
    if (own.type == kTypeString)
    {
      return own.s;
    }
    for (const std::string &parent : {clip + ".moveable", clip})
    {
      for (int d = 1; d <= 12; ++d)
      {
        Value inst = Invoke(ctx, base, view, parent + ".getInstanceAtDepth", {-16384 + d});
        if (inst.type != kTypeString)
        {
          continue;
        }
        Value text = GetVariable(ctx, base, view, inst.s + ".text_txt.text", kTypeString);
        if (text.type == kTypeString)
        {
          return text.s;
        }
      }
    }
    return std::string();
  }

  // A on Campaign Mode with its split-screen item selected: the port's
  // device window instead (split_join.cpp). The item is known by its label.
  bool CampaignSplitPress(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    const std::string group = kScreen + ".mHighlightGroup";
    int sel = int(Number(ctx, base, view, kScreen + ".mCurrentSelection", -1.0));
    Value count = GetVariable(ctx, base, view, group + ".mControls.length");
    int n = count.type == kTypeNumber ? int(count.n) : 0;
    std::vector<std::string> labels;
    for (int i = 0; i < n && i < 12; ++i)
    {
      labels.push_back(ItemLabel(ctx, base, view, Control(group, i) + ".mView.mClip"));
    }
    return sel >= 0 && ao2::split::TakePress(sel, labels);
  }

  // --- The exit item of the main menu ---------------------------------------

  // The main menu (F01_MainMenu) has no way out of the game. The last item's
  // clip (MainMenus.MainMenu.resizableRight_N: "moveable", the TeaButton's
  // view, with the state frames normal / Highlight / Unhighlight / Trigger, and
  // a text sprite holding text_txt) is duplicated one step below it and
  // labelled "Exit". The clone has no TeaControl, so the screen knows nothing
  // of it: the cursor, the pad's down / up and A are handled here, and A or a
  // click closes the game window.
  constexpr int kPortId = 2100; // an item or row of the port's settings (menu_settings.cpp)
  constexpr int kExitId = 2000; // apart from every screen's ids: 700 was the shop's first part category, a click on it closed the game
  // "Выход" in the game's Russian encoding (CP1251 on the Latin-1 code points,
  // ao2::lang::GameText); "EXIT" in the other languages, whose fonts would
  // draw those bytes as accented Latin ("BÛÕÎÄ").
  std::string ExitText() { return ao2::lang::Russian() ? ao2::lang::GameText("Выход") : std::string("EXIT"); }
  constexpr char kExitClip[] = "resizableExit";
  const std::string kTitleScreen = "AO3Screens.F00_TitleScreen";
  const std::string kMainMenu = "AO3Screens.F01_MainMenu";
  const std::string kCampaignMenu = "AO3Screens.F02_Campaign";

  struct ExitItem
  {
    uint32_t object = 0;  // the GFxMovie it was made in
    std::string clip;     // _level0.MainMenus.MainMenu.resizableExit
    std::string source;   // the last item's clip it follows
    double step = 50.0;   // below it
    bool highlighted = false;
    // The items' backgrounds, each as long as its text: the item's holder, the
    // background (depth 5 of "moveable") and the text sprite (depth 7).
    struct Fit
    {
      std::string holder, bar, text;
      bool ready = false, failed = false;
    };
    std::vector<Fit> fits;
    int tries = 0;
    uint32_t checked = 0; // GetTickCount of the next look
  } g_exit;
  uint16_t g_prev_pad = 0; // the pad as the last poll had it, for the presses
  bool g_versus_a = false;    // A was down at the last poll (the Versus guard)
  std::atomic<bool> g_campaign_top{false};  // Campaign Mode is the top screen (player 1's last poll)
  std::atomic<bool> g_screen_up{false};     // a menu screen is up (player 1's last poll)
  std::atomic<uint64_t> g_screen_polled{0}; // GetTickCount64 of that poll
  std::mutex g_top_mutex;
  std::string g_top_name; // g_top_mutex: the top menu screen's movie at that poll ("" none)
  // An A taken by the port (Versus, the exit item), kept from the game until
  // let go: the popup opened for it must not take it as its own press.
  bool g_a_held = false;
  // The game's own popups opened from here (the screen's openPopup): the
  // movie that was not there before is the popup's. While one is up the
  // Versus guard and the exit item are off (its A answers it); none within
  // kPopupWait ms: the port's window instead (fallback).
  constexpr int kVersusPopupId = 2999, kQuitPopupId = 2998, kRestartPopupId = 2997; // past every Shared_PopupDefines id
  constexpr uint32_t kPopupWait = 1500, kAnswerWait = 400;
  struct GamePopup
  {
    bool open = false;
    int id = 0;
    std::string movie;               // its movie, once seen
    std::vector<std::string> before; // the movies when it was asked for
    uint32_t asked = 0, gone = 0;    // GetTickCount: asked for, its movie gone
    std::function<void()> fallback;  // no popup came
    std::function<void(int)> answered; // its button: 0 the first (OK, Yes), -1 not known
  } g_popup;

  // "/A/B" (a clip's _target) as a path: _level0.A.B.
  std::string LevelPath(const std::string &target)
  {
    std::string out = "_level0";
    for (char c : target)
    {
      out += c == '/' ? '.' : c;
    }
    return out;
  }

  bool ExitActive(const Movie &m)
  {
    return m.name == kMainMenu && g_exit.object == m.object && !g_exit.clip.empty();
  }

  void ExitMake(PPCContext &ctx, uint8_t *base, const Movie &m)
  {
    const std::string group = kScreen + ".mHighlightGroup";
    Value count = GetVariable(ctx, base, m.view, group + ".mControls.length");
    int n = count.type == kTypeNumber ? int(count.n) : 0;
    auto holder_of = [&](int i) {
      Value t = GetVariable(ctx, base, m.view, Control(group, i) + ".mView.mClip._parent._target");
      return t.type == kTypeString ? LevelPath(t.s) : std::string();
    };
    std::string last = n >= 2 ? holder_of(n - 1) : std::string(), prev = n >= 2 ? holder_of(n - 2) : std::string();
    size_t dot = last.rfind('.');
    if (last.empty() || prev.empty() || dot == std::string::npos)
    {
      Logf("exit item: the items are not there yet (%d controls)\n", n);
      return;
    }
    double y_last = Number(ctx, base, m.view, last + "._y", 0.0);
    double step = y_last - Number(ctx, base, m.view, prev + "._y", y_last);
    if (step < 20.0 || step > 120.0)
    {
      step = 50.0;
    }
    Invoke(ctx, base, m.view, last + ".duplicateMovieClip", {kExitClip, 3000});
    std::string clip = last.substr(0, dot) + "." + kExitClip;
    if (GetVariable(ctx, base, m.view, clip + "._name").type != kTypeString)
    {
      Logf("exit item: no clone of %s\n", last.c_str());
      return;
    }
    SetNumber(ctx, base, m.view, clip + "._y", y_last + step);
    // The clone starts from the first frame of the holder, where the screen's
    // intro has not run: it takes the original's look (position, alpha, frame).
    for (const char *prop : {"._x", "._alpha", "._xscale", "._yscale"})
    {
      Value v = GetVariable(ctx, base, m.view, last + prop);
      if (v.type == kTypeNumber)
      {
        SetNumber(ctx, base, m.view, clip + prop, v.n);
      }
    }
    Value frame = GetVariable(ctx, base, m.view, last + "._currentframe");
    if (frame.type == kTypeNumber)
    {
      Invoke(ctx, base, m.view, clip + ".gotoAndStop", {int32_t(frame.n)});
    }
    Invoke(ctx, base, m.view, clip + ".moveable.gotoAndStop", {"normal"});
    for (const std::string &p : {last, clip, last + ".moveable", clip + ".moveable"})
    {
      Logf("exit item: %s x %s y %s alpha %s visible %s scale %s/%s frame %s/%s\n", p.c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._x")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._y")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._alpha")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._visible")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._xscale")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._yscale")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._currentframe")).c_str(),
           Describe(GetVariable(ctx, base, m.view, p + "._totalframes")).c_str());
    }
    // The label: the text sprite sits on one of the first depths of "moveable".
    bool labelled = false;
    for (int d = 1; d <= 12 && !labelled; ++d)
    {
      Value inst = Invoke(ctx, base, m.view, clip + ".moveable.getInstanceAtDepth", {-16384 + d});
      if (inst.type == kTypeString &&
          GetVariable(ctx, base, m.view, inst.s + ".text_txt.text").type == kTypeString)
      {
        labelled = SetString(ctx, base, m.view, inst.s + ".text_txt.text", ExitText());
      }
    }
    g_exit.object = m.object;
    g_exit.clip = clip;
    g_exit.source = last;
    g_exit.step = step;
    g_exit.highlighted = false;
    g_exit.fits.clear();
    for (int i = 0; i < n; ++i)
    {
      g_exit.fits.push_back({holder_of(i)});
    }
    g_exit.fits.push_back({clip});
    Logf("exit item: %s at y %.2f (step %.2f, %d items), label %s\n", clip.c_str(), y_last + step, step, n,
         labelled ? "set" : "NOT FOUND");
  }

  // The background of each item as long as its text: the item's own is a fixed
  // strip (the highlighted one reaches far to the left of a short word). Its
  // right end stays, the width is the text's (TextField.textWidth, as the
  // highlight scales it) and a margin.
  constexpr double kBarMargin = 40.0;
  void ExitFit(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    for (ExitItem::Fit &f : g_exit.fits)
    {
      if (f.failed || f.holder.empty())
      {
        continue;
      }
      if (!f.ready)
      {
        Value bar = Invoke(ctx, base, view, f.holder + ".moveable.getInstanceAtDepth", {-16384 + 5});
        Value text = Invoke(ctx, base, view, f.holder + ".moveable.getInstanceAtDepth", {-16384 + 7});
        if (bar.type != kTypeString || text.type != kTypeString ||
            GetVariable(ctx, base, view, text.s + ".text_txt.textWidth").type != kTypeNumber)
        {
          f.failed = true;
          Logf("exit fit: %s has no background / text at depth 5 / 7\n", f.holder.c_str());
          continue;
        }
        f.bar = bar.s;
        f.text = text.s;
        f.ready = true;
        Logf("exit fit: %s background %s text %s\n", f.holder.c_str(), f.bar.c_str(), f.text.c_str());
      }
      Value width = GetVariable(ctx, base, view, f.text + ".text_txt.textWidth");
      Value scale = GetVariable(ctx, base, view, f.text + "._xscale");
      if (width.type != kTypeNumber)
      {
        continue;
      }
      double w = width.n * (scale.type == kTypeNumber ? scale.n / 100.0 : 1.0) + kBarMargin;
      // The background clip is turned a quarter: its length is the clip's
      // _yscale (setting _width would squash its height instead).
      Value now = GetVariable(ctx, base, view, f.bar + "._width");
      Value along = GetVariable(ctx, base, view, f.bar + "._yscale");
      if (now.type == kTypeNumber && along.type == kTypeNumber && now.n > 1.0 && along.n > 0.0 &&
          std::fabs(now.n - w) > 0.5)
      {
        SetNumber(ctx, base, view, f.bar + "._yscale", along.n * w / now.n);
      }
      // A clip a script has set a property of no longer takes the timeline's
      // moves, its colour among them: the background kept the alpha it had
      // when its length was first set (the item highlighted then stayed dark,
      // the others never darkened). So the alpha is set here as well, the
      // timeline's of the frame "moveable" is at (of 256): normal 64, Highlight
      // (frames 41-50) up to 166, Unhighlight (61-65) back; a jump further on
      // passes Unhighlight's tags.
      static constexpr int kHighlight[] = {64, 85, 104, 121, 135, 146, 155, 161, 165, 166}; // frames 41-50
      static constexpr int kUnhighlight[] = {166, 121, 90, 70};                              // frames 61-64
      int frame = int(Number(ctx, base, view, f.holder + ".moveable._currentframe", 1.0));
      int alpha = frame < 41 || frame > 64 ? 64 : frame <= 50 ? kHighlight[frame - 41] : frame <= 60 ? 166 : kUnhighlight[frame - 61];
      SetNumber(ctx, base, view, f.bar + "._alpha", alpha * 100.0 / 256.0);
    }
  }

  // Looked at four times a second: made once the items are there, again when
  // the screen has dropped it.
  void ExitTick(PPCContext &ctx, uint8_t *base, const Movie &m)
  {
    if (g_exit.object != m.object)
    {
      g_exit = ExitItem{};
      g_exit.object = m.object;
      g_exit.clip.clear();
    }
    // Every poll: the clone does what the last item does - the screen's intro
    // fades it in and moves it, and the clone knows nothing of that.
    if (!g_exit.clip.empty())
    {
      for (const char *prop : {"._alpha", "._x"})
      {
        Value v = GetVariable(ctx, base, m.view, g_exit.source + prop);
        if (v.type == kTypeNumber)
        {
          SetNumber(ctx, base, m.view, g_exit.clip + prop, v.n);
        }
      }
      Value y = GetVariable(ctx, base, m.view, g_exit.source + "._y");
      if (y.type == kTypeNumber)
      {
        SetNumber(ctx, base, m.view, g_exit.clip + "._y", y.n + g_exit.step);
      }
      ExitFit(ctx, base, m.view);
    }
    if (int32_t(GetTickCount() - g_exit.checked) < 0)
    {
      return;
    }
    g_exit.checked = GetTickCount() + 250;
    if (!g_exit.clip.empty() && GetVariable(ctx, base, m.view, g_exit.clip + "._name").type == kTypeString)
    {
      return;
    }
    if (g_exit.tries >= 8)
    {
      return;
    }
    ++g_exit.tries;
    g_exit.clip.clear();
    ExitMake(ctx, base, m);
  }

  // The item's highlight. Highlighted, the screen's own highlight is taken
  // off its current item (the pad's A would press that one).
  void ExitHighlight(PPCContext &ctx, uint8_t *base, uint32_t view, bool on)
  {
    if (on == g_exit.highlighted || g_exit.clip.empty())
    {
      return;
    }
    g_exit.highlighted = on;
    Invoke(ctx, base, view, g_exit.clip + ".moveable.gotoAndPlay", {on ? "Highlight" : "Unhighlight"});
    if (on)
    {
      const std::string group = kScreen + ".mHighlightGroup";
      int cur = int(Number(ctx, base, view, kScreen + ".mCurrentSelection", -1.0));
      if (cur >= 0)
      {
        Invoke(ctx, base, view, Control(group, cur) + ".setState", {"Highlighted", 0});
      }
    }
  }

  void QuitGame()
  {
    Logf("exit item: closing the game\n");
    HWND window = g_window ? static_cast<HWND>(g_window->GetNativeWindowHandle()) : nullptr;
    if (window)
    {
      PostMessageW(window, WM_CLOSE, 0, 0);
    }
    else
    {
      ExitProcess(0);
    }
  }

  // --- The game's popups ---------------------------------------------------
  //
  // A screen opens one with its openPopup(title, message, type, id) (the
  // ExternalInterface call OpenPopup); when it closes, the engine tells the
  // screen with its ActionScript PopupClosed(callbackIndex, popupIdentifier)
  // (callbackIndex 0 the first button: OK, Yes), called through the movie's
  // Invoke - the GFxValue array one (path r4, args r6, count r7). Its slot is
  // next to the printf one (kInvoke): 64 or 72, the order of overloads in
  // the vtable being the compiler's. Both entries are wrapped in the function
  // table (the engine calls them through the vtable, so through the table),
  // and a call to "...PopupClosed" with two numbers is the answer.
  constexpr uint32_t kInvokeArraySlots[] = {64, 72};
  PPCFunc *g_invoke_original[std::size(kInvokeArraySlots)] = {};
  std::atomic<int> g_answer_id{-1}, g_answer{-1};

  bool GuestReadable(const uint8_t *base, uint32_t addr, uint32_t size)
  {
    if (addr < 0x10000 || addr > 0xFFFF0000u)
    {
      return false;
    }
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(base + addr, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
      return false;
    }
    return static_cast<const uint8_t *>(info.BaseAddress) + info.RegionSize >= base + addr + size;
  }

  void SeePopupClosed(PPCContext &ctx, uint8_t *base)
  {
    uint32_t path = ctx.r4.u32, args = ctx.r6.u32;
    if (ctx.r7.u32 != 2 || !GuestReadable(base, path, 64) || !GuestReadable(base, args, 2 * kValueSize))
    {
      return;
    }
    std::string name(reinterpret_cast<const char *>(base + path), strnlen(reinterpret_cast<const char *>(base + path), 64));
    constexpr std::string_view kName = "PopupClosed";
    if (name.size() < kName.size() || name.compare(name.size() - kName.size(), kName.size(), kName) != 0)
    {
      return;
    }
    Value button = ReadValue(base, args), id = ReadValue(base, args + kValueSize);
    if (button.type != kTypeNumber || id.type != kTypeNumber)
    {
      return;
    }
    g_answer = int(button.n);
    g_answer_id = int(id.n);
    REXLOG_INFO("menu_mouse: popup {} closed with button {} ({})", int(id.n), int(button.n), name);
  }

  template <size_t I> void InvokeArrayHook(PPCContext &ctx, uint8_t *base)
  {
    SeePopupClosed(ctx, base);
    g_invoke_original[I](ctx, base);
  }
  constexpr PPCFunc *kInvokeArrayHooks[] = {InvokeArrayHook<0>, InvokeArrayHook<1>};

  // Game thread, once: wraps the movie's array Invokes (`view`: any movie).
  void HookPopupAnswers(uint8_t *base, uint32_t view)
  {
    static bool done = false;
    if (done)
    {
      return;
    }
    done = true;
    auto *ks = rex::system::kernel_state();
    auto *dispatcher = ks ? ks->function_dispatcher() : nullptr;
    if (!dispatcher)
    {
      return;
    }
    uint32_t vtable = LoadU32(base, view);
    uint32_t seen[std::size(kInvokeArraySlots)] = {};
    for (size_t i = 0; i < std::size(kInvokeArraySlots); ++i)
    {
      uint32_t fn = LoadU32(base, vtable + kInvokeArraySlots[i]);
      PPCFunc *original = fn ? dispatcher->GetFunction(fn) : nullptr;
      bool again = std::find(std::begin(seen), std::end(seen), fn) != std::end(seen);
      if (!original || again)
      {
        continue;
      }
      seen[i] = fn;
      g_invoke_original[i] = original;
      bool set = dispatcher->SetFunction(fn, kInvokeArrayHooks[i]);
      REXLOG_INFO("menu_mouse: popup answers: vtable +{} = {:08X} wrapped ({})", kInvokeArraySlots[i], fn,
                  set ? "ok" : "failed");
    }
  }

  // Game thread: asks the screen in `view` for a popup (`type`: 1 OK, 2 OK /
  // Cancel) and follows it (TrackPopup).
  void OpenGamePopup(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &title,
                     const std::string &message, int type, int id, std::function<void()> fallback,
                     std::function<void(int)> answered)
  {
    HookPopupAnswers(base, view);
    g_answer_id = -1;
    Invoke(ctx, base, view, kScreen + ".openPopup", {title.c_str(), message.c_str(), type, id});
    g_popup = {};
    g_popup.open = true;
    g_popup.id = id;
    g_popup.asked = GetTickCount();
    g_popup.fallback = std::move(fallback);
    g_popup.answered = std::move(answered);
    for (const Movie &m : Movies(base))
    {
      g_popup.before.push_back(m.name);
    }
  }

  // Game thread, each poll: the popup's movie came, went (its answer), or
  // never came (the fallback).
  void TrackPopup(const std::vector<Movie> &movies)
  {
    if (!g_popup.open)
    {
      return;
    }
    uint32_t now = GetTickCount();
    auto finish = [](auto &&fn, auto... args) {
      g_popup.open = false;
      if (fn)
      {
        auto call = std::move(fn);
        call(args...);
      }
    };
    if (g_popup.movie.empty())
    {
      for (const Movie &m : movies)
      {
        const auto &was = g_popup.before;
        if (std::find(was.begin(), was.end(), m.name) == was.end() && m.name.find("Transition") == std::string::npos)
        {
          g_popup.movie = m.name;
          REXLOG_INFO("menu_mouse: popup {} is {}", g_popup.id, m.name);
          break;
        }
      }
      if (g_popup.movie.empty() && now - g_popup.asked > kPopupWait)
      {
        REXLOG_INFO("menu_mouse: popup {}: none came, the port's window", g_popup.id);
        finish(g_popup.fallback);
      }
      return;
    }
    bool present = std::any_of(movies.begin(), movies.end(), [](const Movie &m) { return m.name == g_popup.movie; });
    if (present)
    {
      g_popup.gone = 0;
      return;
    }
    g_popup.gone = g_popup.gone ? g_popup.gone : now;
    bool known = g_answer_id.load() == g_popup.id;
    if (known || now - g_popup.gone > kAnswerWait)
    {
      int answer = known ? g_answer.load() : -1;
      if (!known)
      {
        REXLOG_WARN("menu_mouse: popup {} closed, its answer not seen", g_popup.id);
      }
      finish(g_popup.answered, answer);
    }
  }

  // The exit item taken: are you sure? The game's popup (OK / Cancel), or
  // the port's window; also the port's when the popup's answer was not seen.
  // F01 closes itself before LoadMultiplayer. Ask while the menu is still
  // active, then issue LoadMultiplayer only on explicit OK.
  enum class ConfirmedMode { None, Versus, Extraction };
  std::atomic<ConfirmedMode> g_mp_confirmed{ConfirmedMode::None};

  void AskMultiplayer(PPCContext &ctx, uint8_t *base, uint32_t view, bool extraction)
  {
    const bool ru = ao2::lang::Russian();
    const std::string title = extraction ? (ru ? "ЭВАКУАЦИЯ" : "EXTRACTION") : (ru ? "ПРОТИВОСТОЯНИЕ" : "VERSUS");
    const std::string line1 = ru ? "Этот режим запускается из отдельного файла .exe."
                                 : "This mode uses a separate .exe file.";
    const std::string line2 = ru ? "Игра автоматически перезапустится за несколько секунд."
                                 : "The game will restart automatically in a few seconds.";
    const auto mode = extraction ? ConfirmedMode::Extraction : ConfirmedMode::Versus;
    auto fallback = [=]() {
      ao2::dialog::Spec spec;
      spec.title = title;
      spec.lines = {line1, line2};
      spec.ok = ru ? "ОК" : "OK";
      spec.cancel = ru ? "ОТМЕНА" : "CANCEL";
      spec.done = [mode](bool ok) {
        if (ok) g_mp_confirmed = mode;
      };
      ao2::dialog::Show("mp_restart", std::move(spec));
    };
    if (!REXCVAR_GET(ao2_game_popups))
    {
      fallback();
      return;
    }
    const auto message = line1 + " " + line2;
    OpenGamePopup(ctx, base, view, ru ? ao2::lang::GameText(title) : title,
                  ru ? ao2::lang::GameText(message) : message, 2 /* PopupType_OkCancel */, kRestartPopupId,
                  fallback, [mode](int button) {
                    if (button == 0) g_mp_confirmed = mode;
                  });
  }

  void AskQuit(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    if (g_popup.open)
    {
      return;
    }
    g_a_held = true;
    bool ru = ao2::lang::Russian();
    auto port_window = [ru]() {
      ao2::dialog::Spec spec;
      spec.title = ru ? "ВЫХОД" : "QUIT";
      spec.lines = {ru ? "Выйти из игры на рабочий стол?" : "Quit the game to the desktop?"};
      spec.ok = ru ? "ВЫЙТИ" : "QUIT";
      spec.cancel = ru ? "ОТМЕНА" : "CANCEL";
      spec.done = [](bool ok) {
        if (ok)
        {
          QuitGame();
        }
      };
      ao2::dialog::Show("quit", std::move(spec));
    };
    if (!REXCVAR_GET(ao2_game_popups))
    {
      port_window();
      return;
    }
    std::string title = ru ? ao2::lang::GameText("ВЫХОД") : "QUIT";
    std::string message = ru ? ao2::lang::GameText("Выйти из игры на рабочий стол?") : "Quit the game to the desktop?";
    OpenGamePopup(ctx, base, view, title, message, 2 /* PopupType_OkCancel */, kQuitPopupId, port_window,
                  [port_window](int button) {
                    if (button == 0)
                    {
                      QuitGame();
                    }
                    else if (button < 0)
                    {
                      port_window();
                    }
                  });
  }

  void UpdateTitlePrompt(PPCContext &ctx, uint8_t *base, const Movie &m)
  {
    const std::string path = kScreen + ".mScreen.mPressStart.mSubClip.mText.text";
    static uint32_t object = 0, next_check = 0;
    static std::string original;
    uint32_t now = GetTickCount();
    if (m.object != object)
    {
      object = m.object;
      original.clear();
      next_check = now;
    }
    if (int32_t(now - next_check) < 0)
    {
      return;
    }
    next_check = now + 100;
    Value current = GetVariable(ctx, base, m.view, path);
    if (current.type != kTypeString || current.s.empty())
    {
      return;
    }
    if (original.empty())
    {
      original = current.s;
    }
    bool russian = ao2::lang::Russian();
    std::string text = ao2::prompts::KeyboardInputActive()
                           ? (russian ? ao2::lang::GameText("Нажмите Enter") : "Press Enter")
                           : (russian ? ao2::lang::GameText("Нажмите START") : original);
    if (current.s != text)
    {
      SetString(ctx, base, m.view, path, text);
    }
  }

  uint16_t g_main_direction = 0;
  uint32_t g_main_next_step = 0;

  // Drive the whole list with one repeat timer so the native group cannot
  // wrap past the port's Exit item while a direction is held.
  uint16_t ExitKeys(PPCContext &ctx, uint8_t *base, const Movie &m, uint16_t buttons, int16_t ly, bool &strip_stick)
  {
    uint16_t pressed = uint16_t(buttons & ~g_prev_pad);
    g_prev_pad = buttons;
    if (!ExitActive(m) || g_popup.open)
    {
      g_main_direction = 0;
      return buttons;
    }

    constexpr int16_t kStickDeadzone = 16000;
    constexpr uint16_t kVertical = kButtonUp | kButtonDown;
    uint16_t direction = uint16_t((buttons & kVertical) | (ly > kStickDeadzone ? kButtonUp : 0) |
                                  (ly < -kStickDeadzone ? kButtonDown : 0));
    strip_stick = ly != 0;
    buttons = uint16_t(buttons & ~kVertical);
    if (direction == kVertical)
    {
      direction = 0;
    }
    uint32_t now = GetTickCount();
    bool step = direction && (direction != g_main_direction || int32_t(now - g_main_next_step) >= 0);
    if (step)
    {
      g_main_next_step = now + (direction == g_main_direction ? 140 : 350);
    }
    g_main_direction = direction;

    bool allowed = (step || (g_exit.highlighted && (pressed & kButtonA))) &&
                   IsTrue(Invoke(ctx, base, m.view, kScreen + ".isInputAllowed", {}));
    if (allowed && g_exit.highlighted && (pressed & kButtonA))
    {
      AskQuit(ctx, base, m.view);
    }
    else if (allowed && step)
    {
      bool up = direction == kButtonUp;
      const std::string group = kScreen + ".mHighlightGroup";
      int n = int(Number(ctx, base, m.view, group + ".mControls.length", 0.0));
      // The native group skips disabled items, so find the enabled item
      // adjoining Exit in the direction of travel.
      bool from_exit = g_exit.highlighted;
      bool first = up != from_exit;
      int edge = first ? 0 : n - 1;
      int delta = first ? 1 : -1;
      while (edge >= 0 && edge < n &&
             !IsTrue(Invoke(ctx, base, m.view, Control(group, edge) + ".isEnabled", {})))
      {
        edge += delta;
      }
      if (edge >= 0 && edge < n)
      {
        if (from_exit)
        {
          ExitHighlight(ctx, base, m.view, false);
          HighlightControl(ctx, base, m.view, group, edge);
          SetNumber(ctx, base, m.view, kScreen + ".mCurrentSelection", edge);
        }
        else if (int(Number(ctx, base, m.view, kScreen + ".mCurrentSelection", -1.0)) == edge)
        {
          ExitHighlight(ctx, base, m.view, true);
        }
        else
        {
          Invoke(ctx, base, m.view, kScreen + ".localKeyDownHandler", {up ? 38 : 40, 0});
        }
      }
    }
    return g_exit.highlighted ? uint16_t(buttons & ~kButtonA) : buttons;
  }

  // What the cursor is on: `id` an item (>= 0, one number per item of the
  // screen), -1 nothing, kNoItems a screen without items this knows; a click
  // on it presses `click`.
  struct Target
  {
    int id = -1;
    uint32_t click = 0; // pad buttons, kLeftTrigger / kRightTrigger
    std::string group; // a TeaHighlightGroup item: its group and index
    int index = -1;
    int row = -1, spot = -1, column = -1; // a preset mask: its row, and where the row is shown
    bool retry = false; // pointed at again every kRetryMs while the cursor stays on it
  };
  constexpr uint32_t kRetryMs = 500;

  // F13_Save.
  Target SaveTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    Target t;
    if (IsTrue(GetVariable(ctx, base, view, kScreen + ".mInputsDisabled")))
    {
      return t;
    }
    bool slots = Number(ctx, base, view, kScreen + ".mState") == 0.0;
    t.group = kScreen + (slots ? ".mSlotsHighlightGroup" : ".mOptionsHighlightGroup");
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
    t.id = t.index < 0 ? t.index : t.index + (slots ? 0 : 100);
    t.click = kButtonA;
    return t;
  }

  void PointSave(PPCContext &ctx, uint8_t *base, uint32_t view, const Target &t)
  {
    HighlightControl(ctx, base, view, t.group, t.index);
    SetNumber(ctx, base, view, kScreen + ".mCurrentSelection", t.index);
    if (t.id < 100)
    {
      Invoke(ctx, base, view, kScreen + ".UpdateSaveSlotMovie", {t.index});
    }
  }

  // F12_Appearance.
  constexpr int kPresetsPerRow = 5;
  constexpr int kCustomsId = 100, kArrowDownId = 200, kArrowUpId = 201;
  const std::string kPresetRows = "_global.F12_Appearance.kNumPresetScrollListRows"; // a static

  Target AppearanceTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    Target t;
    if (IsTrue(Invoke(ctx, base, view, kScreen + ".mScrollList.isScrolling", {})))
    {
      return t;
    }
    const std::string list = kScreen + ".mScreen.mcPresetMaskScrollList";
    for (int up = 0; up < 2; ++up)
    {
      std::string arrow = list + (up ? ".mcArrowUp" : ".mcArrowDown");
      if (IsTrue(GetVariable(ctx, base, view, arrow + "._visible")) && HitTest(ctx, base, view, arrow, x, y))
      {
        t.id = up ? kArrowUpId : kArrowDownId;
        t.click = up ? kButtonUp : kButtonDown;
        return t;
      }
    }
    t.click = kButtonA;
    const std::string presets = kScreen + ".mPresetsHighlightGroup";
    int spots = int(Number(ctx, base, view, kPresetRows, 3.0));
    int top = int(Number(ctx, base, view, kScreen + ".mCurrentPresetRow", 0.0) -
                  Number(ctx, base, view, kScreen + ".mCurrentPresetScrollListRow", 0.0));
    int count = int(Number(ctx, base, view, kScreen + ".mNumPresets", 0.0));
    for (int spot = 0; spot < std::min(spots, 8); ++spot)
    {
      Value clip_row = Invoke(ctx, base, view, kScreen + ".mScrollList.getClipIndexForSpotIndex", {spot + 1});
      if (clip_row.type != kTypeNumber)
      {
        continue;
      }
      for (int column = 0; column < kPresetsPerRow; ++column)
      {
        int row = top + spot;
        int control = int(clip_row.n) * kPresetsPerRow + column;
        if (row * kPresetsPerRow + column >= count ||
            !HitTest(ctx, base, view, Control(presets, control) + ".mView.mClip", x, y))
        {
          continue;
        }
        t.id = row * kPresetsPerRow + column;
        t.row = row;
        t.spot = spot;
        t.column = column;
        return t;
      }
    }
    t.group = kScreen + ".mCustomsHighlightGroup";
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
    t.id = t.index < 0 ? -1 : kCustomsId + t.index;
    return t;
  }

  // Into mode 1 (the presets) or 2 (the custom masks) as the pad goes: B back
  // to the lists (mode 0, the list unselected), then A on the list
  // (mListSelectionHighlightGroup: presets, custom masks) - its trigger
  // selects it and sets the mode.
  void EnterAppearanceMode(PPCContext &ctx, uint8_t *base, uint32_t view, int mode)
  {
    const std::string lists = kScreen + ".mListSelectionHighlightGroup";
    int now = int(Number(ctx, base, view, kScreen + ".mCurrentMode", 0.0));
    if (now == mode)
    {
      return;
    }
    if (now != 0)
    {
      int list = int(Number(ctx, base, view, kScreen + ".mCurrentListSelection", 0.0));
      Invoke(ctx, base, view, Control(lists, list) + ".setSelected", {0});
    }
    SetNumber(ctx, base, view, kScreen + ".mCurrentMode", 0);
    SetNumber(ctx, base, view, kScreen + ".mCurrentListSelection", mode - 1);
    HighlightControl(ctx, base, view, lists, mode - 1);
    Invoke(ctx, base, view, Control(lists, mode - 1) + ".trigger", {});
  }

  // The pad handler's state for the item (and the mode it is in), shown by
  // RefreshDisplay as after a press.
  void PointAppearance(PPCContext &ctx, uint8_t *base, uint32_t view, const Target &t, bool click)
  {
    auto set = [&](const char *name, double n) { SetNumber(ctx, base, view, kScreen + "." + name, n); };
    bool arrow = t.id == kArrowDownId || t.id == kArrowUpId;
    if (arrow && !click)
    {
      return;
    }
    EnterAppearanceMode(ctx, base, view, t.id >= kCustomsId && !arrow ? 2 : 1);
    if (arrow)
    {
      // The highlight onto the last (first) row shown: the press scrolls.
      double row = Number(ctx, base, view, kScreen + ".mCurrentPresetRow", 0.0);
      double spot = Number(ctx, base, view, kScreen + ".mCurrentPresetScrollListRow", 0.0);
      double to = t.id == kArrowDownId ? Number(ctx, base, view, kPresetRows, 3.0) - 1.0 : 0.0;
      set("mCurrentPresetRow", row - spot + to);
      set("mCurrentPresetScrollListRow", to);
    }
    else if (t.id >= kCustomsId)
    {
      set("mCurrentCustomColumn", t.index);
    }
    else
    {
      set("mCurrentPresetRow", t.row);
      set("mCurrentPresetScrollListRow", t.spot);
      set("mCurrentPresetColumn", t.column);
    }
    Invoke(ctx, base, view, kScreen + ".RefreshDisplay", {});
  }

  // Most screens.
  Target DefaultTarget(PPCContext &ctx, uint8_t *base, const Movie &movie, int32_t x, int32_t y)
  {
    const uint32_t view = movie.view;
    std::string_view group = ".mHighlightGroup";
    if (movie.name == "AO3Screens.F14_ChapterSelection")
      group = ".mScrollHighlightGroup";
    else if (movie.name == "AO3Screens.F16_MoralityMoments")
      group = ".mTVHighlightGroup";
    else if (movie.name == "AO3Screens.F18_OnlineCampaignLobby")
      group = ".mSettingsHighlightGroup";
    else if (movie.name == "AO3InGameScreens.G05_CivilianIDCards")
      group = ".mCardsHighlightGroup";
    else if (movie.name == "AO3InGameScreens.G06_Collectables")
      group = ".mCollectablesHighlightGroup";
    else if (movie.name == "AO3InGameScreens.G12_Objectives")
      group = ".mObjectivesHighlightGroup";
    else if (movie.name == "AO3InGameScreens.G14_ReportOnlinePlayer")
      group = Number(ctx, base, view, kScreen + ".mCurrentMode") == 0 ? ".mMenuHighlightGroup"
                                                                     : ".mComplaintHighlightGroup";

    Target t;
    t.group = kScreen + std::string(group);
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
    t.id = t.index;
    if (group == ".mSettingsHighlightGroup")
      t.click = kButtonRight; // difficulty and gear are cycled with Right in the lobby
    else if (group != ".mCardsHighlightGroup" && group != ".mObjectivesHighlightGroup")
      t.click = kButtonA;
    return t;
  }

  // Most screens also keep the index of the highlighted item (the one the
  // pad's left / right change, the one highlighted again when the screen
  // comes back) in mCurrentSelection: kept in step.
  void PointDefault(PPCContext &ctx, uint8_t *base, uint32_t view, const Target &t)
  {
    ExitHighlight(ctx, base, view, false);
    HighlightControl(ctx, base, view, t.group, t.index);
    if (t.group == kScreen + ".mTVHighlightGroup")
    {
      // The four reusable rows are indexed modulo four by the scroll list.
      constexpr int kRows = 4, kColumns = 4;
      const int row = int(Number(ctx, base, view, kScreen + ".mRowIndex"));
      const int visible = int(Number(ctx, base, view, kScreen + ".mCurrentVisibleRow"));
      const int first = std::max(0, row - visible);
      const int offset = (t.index / kColumns + kRows - first % kRows) % kRows;
      SetNumber(ctx, base, view, kScreen + ".mRowIndex", first + offset);
      SetNumber(ctx, base, view, kScreen + ".mCurrentVisibleRow", offset);
      SetNumber(ctx, base, view, kScreen + ".mColumnIndex", t.index % kColumns);
      return;
    }
    const std::string selection = kScreen + (t.group == kScreen + ".mMenuHighlightGroup" ? ".mCurrentMenuSelection"
                                          : t.group == kScreen + ".mComplaintHighlightGroup" ? ".mCurrentComplaintSelection"
                                                                                              : ".mCurrentSelection");
    if (GetVariable(ctx, base, view, selection).type == kTypeNumber)
    {
      SetNumber(ctx, base, view, selection, t.index);
    }
  }

  // F15_CharacterSelection: mMenuState CHARACTER_SELECT (0) - the two
  // characters (mCharacterHighlightGroup), left / right toggle between them
  // (mCurrentCharacterSelection), A goes on - or PLAYER_SETTINGS (1) - the
  // settings rows of the player's character (mRiosSettingsHighlightGroup or
  // mSalemSettingsHighlightGroup, by mCurrentCharacterSelection with one pad;
  // the row in mCurrentRiosSelection / mCurrentSalemSelection), up / down
  // move between them, left / right change the value, A is ready.
  constexpr int kSettingsId = 100;

  Target CharacterTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    Target t;
    if (IsTrue(GetVariable(ctx, base, view, kScreen + ".mInputsDisabled")))
    {
      return t;
    }
    double state = Number(ctx, base, view, kScreen + ".mMenuState");
    bool salem = Number(ctx, base, view, kScreen + ".mCurrentCharacterSelection", 0.0) != 0.0;
    if (state == Number(ctx, base, view, kScreen + ".CHARACTER_SELECT"))
    {
      // The characters themselves are 3D, their clips only the name plates
      // below them: the cursor anywhere above or on a plate (its bounds at
      // the plate's height) is on that character.
      t.group = kScreen + ".mCharacterHighlightGroup";
      for (int i = 0; i < 2 && t.index < 0; ++i)
      {
        std::string clip = Control(t.group, i) + ".mView.mClip";
        int32_t plate = int32_t(Number(ctx, base, view, clip + "._y", 0.0));
        if (y <= plate + 80 && IsTrue(Invoke(ctx, base, view, clip + ".hitTest", {x, plate, 0})))
        {
          t.index = i;
        }
      }
      t.id = t.index;
      // On the other character: the toggle first, again until it took (a
      // press while the screen still comes in is lost).
      t.retry = t.index >= 0 && (t.index != 0) != salem;
      t.click = t.retry ? kButtonLeft : kButtonA;
      return t;
    }
    if (state != Number(ctx, base, view, kScreen + ".PLAYER_SETTINGS") ||
        IsTrue(GetVariable(ctx, base, view, kScreen + (salem ? ".bSalemPlayerReady" : ".bRiosPlayerReady"))))
    {
      return t;
    }
    t.group = kScreen + (salem ? ".mSalemSettingsHighlightGroup" : ".mRiosSettingsHighlightGroup");
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
    t.id = t.index < 0 ? -1 : kSettingsId + t.index;
    t.click = kButtonRight;
    return t;
  }

  // The pad buttons to press for it.
  uint16_t PointCharacter(PPCContext &ctx, uint8_t *base, uint32_t view, const Target &t)
  {
    bool salem = Number(ctx, base, view, kScreen + ".mCurrentCharacterSelection", 0.0) != 0.0;
    if (t.id < kSettingsId)
    {
      return (t.index != 0) != salem ? kButtonLeft : 0;
    }
    HighlightControl(ctx, base, view, t.group, t.index);
    SetNumber(ctx, base, view, kScreen + (salem ? ".mCurrentSalemSelection" : ".mCurrentRiosSelection"), t.index);
    return 0;
  }

  // The button prompts at the bottom (mScreen.helpbar.helpbarbutton<n>, their
  // labels to the right): a click on one is its button, on every screen.
  // Most screens have the A, B, X, Y icons as helpbarbutton0..3; the weapon
  // customization (G01) its own (kShopHelpbar).
  constexpr int kHelpbarId = 300;
  constexpr uint32_t kLeftTriggerButton = 1u << 16, kRightTriggerButton = 1u << 17; // Target.click beyond the buttons

  bool HelpbarTextAt(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &field)
  {
    if (!IsTrue(GetVariable(ctx, base, view, field + "._visible")))
      return false;
    const double x = Number(ctx, base, view, field + "._xmouse", -1);
    const double y = Number(ctx, base, view, field + "._ymouse", -1);
    return x >= 0 && y >= 0 && x <= Number(ctx, base, view, field + "._width", -1) &&
           y <= Number(ctx, base, view, field + "._height", -1);
  }

  Target HelpbarTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y,
                       const std::vector<uint32_t> &buttons)
  {
    Target t;
    const std::string helpbar = kScreen + ".mScreen.helpbar";
    if (!IsTrue(GetVariable(ctx, base, view, helpbar + "._visible")) ||
        !IsTrue(Invoke(ctx, base, view, helpbar + ".hitTest", {x, y, 0})))
    {
      return t;
    }
    std::vector<bool> fallback(buttons.size());
    // Test every glyph before testing text boxes that may extend over it.
    for (size_t n = 0; n < buttons.size(); ++n)
    {
      if (!buttons[n])
        continue;
      const std::string icon = helpbar + ".helpbarbutton" + std::to_string(n);
      if (IsTrue(GetVariable(ctx, base, view, icon + "._visible")))
      {
        if (IsTrue(Invoke(ctx, base, view, icon + ".hitTest", {x, y, 0})))
          return Target{kHelpbarId + int(n), buttons[n]};
        fallback[n] = buttons[n] != kLeftTriggerButton && buttons[n] != kRightTriggerButton && buttons[n] != 0x0080;
      }
    }
    for (size_t n = 0; n < buttons.size(); ++n)
    {
      if (!buttons[n])
        continue;
      const std::string index = std::to_string(n);
      const std::string numbered[] = {helpbar + ".helpbartext" + index, helpbar + ".helpbarbutton" + index + "text"};
      for (const std::string &field : numbered)
      {
        if (HelpbarTextAt(ctx, base, view, field))
          return Target{kHelpbarId + int(n), buttons[n]};
        if (GetVariable(ctx, base, view, field + "._visible").type != kTypeUndefined)
          fallback[n] = false;
      }
      if (buttons[n] == kButtonA || buttons[n] == kButtonB)
      {
        const char letter = buttons[n] == kButtonA ? 'A' : 'B';
        const std::string named[] = {helpbar + "." + letter + "Text", helpbar + ".button" + letter + "_txt"};
        for (const std::string &field : named)
        {
          if (HelpbarTextAt(ctx, base, view, field))
            return Target{kHelpbarId + int(n), buttons[n]};
          if (GetVariable(ctx, base, view, field + "._visible").type != kTypeUndefined)
            fallback[n] = false;
        }
      }
    }
    // Unnamed labels in the original art follow their icon.
    for (int32_t dx = 15; dx <= 300; dx += 15)
    {
      for (size_t n = 0; n < buttons.size(); ++n)
      {
        if (fallback[n] &&
            HitTest(ctx, base, view, helpbar + ".helpbarbutton" + std::to_string(n), x - dx, y))
        {
          t.id = kHelpbarId + int(n);
          t.click = buttons[n];
          return t;
        }
      }
    }
    return t;
  }

  // G01_WeaponCustomization, the shop (AO3InGameScreens): the guns
  // (mCurrentMode 0) or the parts of the one being customized (1).
  //  - mode 0: four tabs (mWeaponTypeHighlightGroup: primary, secondary,
  //    special, extras; LT / RT on the pad), the guns of the tab in a scroll
  //    list of kNumWeaponsDisplayed rows (mWeaponSelectionHighlightGroup, the
  //    clips reused as it scrolls; up / down move the highlight
  //    mWeaponsScrollListSpotIndex and scroll at the ends), arrows above and
  //    below it. A buys or equips the highlighted gun (by mInputConfig), Y
  //    customizes it, X equips it to the special slot.
  //  - mode 1: the part categories (mPartCategoryHighlightGroup; up / down),
  //    the parts of one in a scroll list of three (mPartHighlightGroup): the
  //    middle one is the highlighted part, left / right scroll; A buys or
  //    equips it.
  //  - the contextual help (mContextualHelpVisible; Back) and the free
  //    camera (mInFreeCamMode; R3, the sticks turn the gun) close with B.
  // The pad's handler (localKeyDownHandler) ignores everything while a list
  // scrolls (m*ScrollListWasScrolling) or the camera moves
  // (mInFreeCamTransition).
  // The helpbar's icons (helpbarconfig<mInputConfig> frames, the icons
  // imported from Shared_ArtInGame): 1 A, 2 B, 3 Y, 4 X, 5 LT, 6 RT, 7 R3, 8
  // Back; with the free camera 7 and 8 are the sticks.
  constexpr uint32_t kLeftTrigger = kLeftTriggerButton, kRightTrigger = kRightTriggerButton;
  constexpr uint16_t kButtonBack = 0x0020, kButtonR3 = 0x0080;
  const std::vector<uint32_t> kHelpbarButtons = {kButtonA, kButtonB, kButtonX, kButtonY};
  const std::vector<uint32_t> kMainHelpbar = {kButtonA, kButtonX};
  const std::vector<uint32_t> kLobbyHelpbar = {kButtonB, kButtonA, kButtonY, kButtonX};
  const std::vector<uint32_t> kShopHelpbar = {0,         kButtonA,     kButtonB,      kButtonY, kButtonX,
                                              kLeftTrigger, kRightTrigger, kButtonR3, kButtonBack};
  const std::vector<uint32_t> kShopFreeCamHelpbar = {0, 0, kButtonB};

  Target PopupTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    // P01 puts each glyph and label in a separate mcButton clip instead
    // of placing the buttons together in the screen's standard helpbar.
    const int count = int(std::clamp(Number(ctx, base, view, kScreen + ".mNumButtons", 0), 0.0, 4.0));
    for (int i = 0; i < count; ++i)
    {
      const std::string index = std::to_string(i);
      const std::string button = kScreen + ".mScreen.helpbar.mcButton" + index;
      if (IsTrue(GetVariable(ctx, base, view, button + "._visible")) &&
          IsTrue(Invoke(ctx, base, view, button + ".hitTest", {x, y, 0})))
      {
        // P01 looks up its own button IDs (0=A, 1=B, 2=X, 3=Y) in
        // mButtons after translating the game's keyboard/controller key code.
        const Value button_id = GetVariable(ctx, base, view, kScreen + ".mButtons." + index);
        for (size_t j = 0; button_id.type == kTypeNumber && j < kHelpbarButtons.size(); ++j)
        {
          if (button_id.n == double(j))
          {
            Target t;
            t.id = kHelpbarId + i;
            t.click = kHelpbarButtons[j];
            return t;
          }
        }
      }
    }
    return {};
  }

  constexpr int kShopTabId = 400, kShopGunId = 500, kShopArrowUpId = 600, kShopArrowDownId = 601,
                kShopCategoryId = 700, kShopPartId = 800, kShopArrowLeftId = 900, kShopArrowRightId = 901,
                kShopHelpId = 1000;
  constexpr int kShopPartsShown = 3; // G01_WeaponCustomization.kNumPartsDisplayed: the middle one is the part
  constexpr double kShopEquipped = 4; // mInputConfig kWeaponEquipped: A does nothing, Y customizes

  bool IsShop(const Movie &m) { return m.name.ends_with("G01_WeaponCustomization"); }

  // Steps a TeaHighlightGroup (highlightNextControl / highlightPreviousControl,
  // as the pad's handler does) from `selection` to `target`; true if it
  // stepped. The selection itself follows later (the group's observers are
  // told after the call), so use the index returned by the group. It skips disabled controls.
  bool StepGroupTo(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &group,
                   const std::string &selection, int target)
  {
    int now = int(Number(ctx, base, view, selection, -1.0));
    if (now < 0 || IsTrue(Invoke(ctx, base, view, Control(group, target) + ".getState", {"Highlighted"})))
    {
      return false;
    }
    const std::string method = group + (target < now ? ".highlightPreviousControl" : ".highlightNextControl");
    int count = std::clamp(int(Number(ctx, base, view, group + ".mControls.length", 0)), 0, 64);
    for (int n = 0; n < count; ++n)
    {
      Value selected = Invoke(ctx, base, view, method, {});
      if (selected.type != kTypeNumber || selected.n < 0)
        break;
      if (selected.n == target)
        return true;
    }
    return false;
  }

  // The shop's state the pad's handler looks at before anything, and a
  // scroll started this frame (m*WasScrolling is set on the next one).
  bool ShopBusy(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    return IsTrue(GetVariable(ctx, base, view, kScreen + ".mInFreeCamTransition")) ||
           IsTrue(GetVariable(ctx, base, view, kScreen + ".mWeaponsScrollListWasScrolling")) ||
           IsTrue(GetVariable(ctx, base, view, kScreen + ".mPartsScrollListWasScrolling")) ||
           IsTrue(Invoke(ctx, base, view, kScreen + ".mWeaponsScrollList.isScrolling", {})) ||
           IsTrue(Invoke(ctx, base, view, kScreen + ".mPartsScrollList.isScrolling", {}));
  }

  // An arrow (a TeaSimpleButton over clip `clip`) the cursor is on, enabled.
  bool ShopArrowAt(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &button, const std::string &clip,
                   int32_t x, int32_t y)
  {
    return IsTrue(GetVariable(ctx, base, view, clip + "._visible")) &&
           IsTrue(Invoke(ctx, base, view, kScreen + "." + button + ".isEnabled", {})) &&
           HitTest(ctx, base, view, clip, x, y);
  }

  // A tab's label clip and button art may extend across the neighbour.
  // Compare distances to the four label centres in the common parent space.
  int ShopTabAt(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    const std::string tabs = kScreen + ".mScreen.mcWeaponTypeSelection";
    double nearest = 1e20;
    int result = -1;
    for (int i = 0; i < 4; ++i)
    {
      std::string button = tabs + ".WeaponButton" + std::to_string(i);
      if (!HitTest(ctx, base, view, button, x, y))
        continue;
      std::string field = button + ".mText.mText";
      double width = Number(ctx, base, view, field + "._width", 0);
      double mouse = Number(ctx, base, view, button + ".mText._xmouse", 1e10) -
                     Number(ctx, base, view, field + "._x", 0);
      double distance = std::abs(mouse - width * 0.5);
      if (distance < nearest)
      {
        nearest = distance;
        result = i;
      }
    }
    return result;
  }

  uint32_t pending_tab_view = 0;
  int pending_tab = -1;
  bool pending_tab_rebuild = false;

  Target ShopTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    Target t;
    if (IsTrue(GetVariable(ctx, base, view, kScreen + ".mContextualHelpVisible")))
    {
      // The help over the screen: a click anywhere closes it.
      t.id = kShopHelpId;
      t.click = kButtonB;
      return t;
    }
    if (IsTrue(GetVariable(ctx, base, view, kScreen + ".mInFreeCamMode")))
      return t;
    if (Number(ctx, base, view, kScreen + ".mCurrentMode", -1) == 0)
    {
      t.index = ShopTabAt(ctx, base, view, x, y);
      if (t.index >= 0)
      {
        t.id = kShopTabId + t.index;
        return t;
      }
    }
    if (ShopBusy(ctx, base, view))
      return t;
    const std::string clips = kScreen + ".mScreen";
    if (Number(ctx, base, view, kScreen + ".mCurrentMode", 0.0) == 0.0)
    {
      if (ShopArrowAt(ctx, base, view, "mWeaponsScrollListUpArrow", clips + ".mcWeaponScrollList.mUpArrow", x, y))
      {
        t.id = kShopArrowUpId;
        t.click = kButtonUp;
        return t;
      }
      if (ShopArrowAt(ctx, base, view, "mWeaponsScrollListDownArrow", clips + ".mcWeaponScrollList.mDownArrow", x,
                      y))
      {
        t.id = kShopArrowDownId;
        t.click = kButtonDown;
        return t;
      }
      // The rows shown: spots 0..kNumWeaponsDisplayed-1 (the list's spots
      // 1.., spot 0 the row scrolling out), as many as the tab has guns.
      t.group = kScreen + ".mWeaponSelectionHighlightGroup";
      t.index = -1;
      if (GetVariable(ctx, base, view, kScreen + ".mWeaponsScrollList").type == kTypeUndefined)
      {
        return t; // a tab just changed: the list comes in a moment later
      }
      int shown = int(Number(ctx, base, view, "_global.G01_WeaponCustomization.kNumWeaponsDisplayed", 7.0));
      int guns = int(Number(ctx, base, view,
                            kScreen + ".mAllWeapons." +
                                std::to_string(int(Number(ctx, base, view, kScreen + ".mWeaponTypeSelection", 0.0))) +
                                ".length",
                            0.0));
      for (int spot = 0; spot < std::min({shown, guns, 16}); ++spot)
      {
        Value clip = Invoke(ctx, base, view, kScreen + ".mWeaponsScrollList.getClipIndexForSpotIndex", {spot + 1});
        if (clip.type == kTypeNumber && HitTest(ctx, base, view, Control(t.group, int(clip.n)) + ".mView.mClip", x, y))
        {
          t.id = kShopGunId + spot;
          t.index = int(clip.n);
          t.row = spot;
          return t; // PointShop: selected on a click, A / Y on a double one
        }
      }
      return t;
    }
    if (ShopArrowAt(ctx, base, view, "mPartsScrollListLeftArrow", clips + ".mcPartScrollList.mLeftArrow", x, y))
    {
      t.id = kShopArrowLeftId;
      t.click = kButtonLeft;
      return t;
    }
    if (ShopArrowAt(ctx, base, view, "mPartsScrollListRightArrow", clips + ".mcPartScrollList.mRightArrow", x, y))
    {
      t.id = kShopArrowRightId;
      t.click = kButtonRight;
      return t;
    }
    t.group = kScreen + ".mPartCategoryHighlightGroup";
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
    if (t.index >= 0)
    {
      t.id = kShopCategoryId + t.index;
      return t;
    }
    // The parts shown: spots 1..3 of the list, the middle one the part; a
    // click on one at the side scrolls it into the middle.
    t.group = kScreen + ".mPartHighlightGroup";
    t.index = -1;
    for (int spot = 1; spot <= kShopPartsShown; ++spot)
    {
      Value clip = Invoke(ctx, base, view, kScreen + ".mPartsScrollList.getClipIndexForSpotIndex", {spot});
      if (clip.type != kTypeNumber || !HitTest(ctx, base, view, Control(t.group, int(clip.n)) + ".mView.mClip", x, y))
      {
        continue;
      }
      int middle = (kShopPartsShown + 1) / 2;
      int dir = spot - middle;
      if (dir && !IsTrue(Invoke(ctx, base, view, kScreen + ".mPartsScrollList.canScroll", {dir})))
      {
        return t; // an empty spot past the end
      }
      t.id = kShopPartId + spot;
      t.click = dir < 0 ? kButtonLeft : dir > 0 ? kButtonRight : kButtonA;
      return t;
    }
    return t;
  }

  bool g_double_click = false; // the click being handled is the second of a double click (PointAt)

  // As on a PC: a click on a gun selects it (highlighted as the pad's up /
  // down do it: its model and stats come up), a double click is the pad's A
  // on it (buys, equips; the one equipped already is customized, Y). A part
  // at the side scrolls into the middle on a click; the middle one is A on a
  // double click. A click on a tab or a category picks it as the pad's LT /
  // RT, up / down do. The cursor going over them does nothing. The pad
  // buttons to press now.
  uint32_t PointShop(PPCContext &ctx, uint8_t *base, uint32_t view, Target &t, bool click)
  {
    if (!click)
    {
      t.click = 0;
      return 0;
    }
    if (t.id >= kShopGunId && t.id < kShopArrowUpId)
    {
      t.click = 0;
      if (t.row != int(Number(ctx, base, view, kScreen + ".mWeaponsScrollListSpotIndex", -1.0)) ||
          !IsTrue(Invoke(ctx, base, view, Control(t.group, t.index) + ".getState", {"Highlighted"})))
      {
        SetNumber(ctx, base, view, kScreen + ".mWeaponsScrollListSpotIndex", t.row);
        HighlightControl(ctx, base, view, t.group, t.index);
        Invoke(ctx, base, view, kScreen + ".playSound", {"Play_WC_Toggle_MainPage"});
        return 0;
      }
      if (g_double_click)
      {
        t.click = Number(ctx, base, view, kScreen + ".mInputConfig") == kShopEquipped ? kButtonY : kButtonA;
      }
      return 0;
    }
    if (t.id >= kShopPartId && t.id < kShopArrowLeftId && t.click == kButtonA && !g_double_click)
    {
      t.click = 0; // the part in the middle is the one highlighted already
      return 0;
    }
    if (t.id == kShopArrowUpId || t.id == kShopArrowDownId)
    {
      // The highlight onto the first (last) row shown: the press scrolls.
      int guns = std::min(int(Number(ctx, base, view, "_global.G01_WeaponCustomization.kNumWeaponsDisplayed", 7.0)),
                          int(Number(ctx, base, view,
                                     kScreen + ".mAllWeapons." +
                                         std::to_string(int(Number(ctx, base, view, kScreen + ".mWeaponTypeSelection",
                                                                   0.0))) +
                                         ".length",
                                     1.0)));
      SetNumber(ctx, base, view, kScreen + ".mWeaponsScrollListSpotIndex", t.id == kShopArrowUpId ? 0 : guns - 1);
      return 0;
    }
    if (t.id >= kShopTabId && t.id < kShopGunId)
    {
      pending_tab = t.index;
      pending_tab_view = view;
      pending_tab_rebuild = false;
      return 0;
    }
    if (t.id >= kShopCategoryId && t.id < kShopPartId)
    {
      // The same as the pad's up / down: the equipped part back, the step,
      // the category's sound.
      int now = int(Number(ctx, base, view, kScreen + ".mPartCategorySelection", -1.0));
      if (now >= 0 && now != t.index)
      {
        Invoke(ctx, base, view, kScreen + ".RestoreEquippedPart", {});
        if (StepGroupTo(ctx, base, view, kScreen + ".mPartCategoryHighlightGroup",
                        kScreen + ".mPartCategorySelection", t.index))
        {
          Value category = GetVariable(ctx, base, view,
                                       kScreen + ".mPartCategoryIdentifiers." + std::to_string(t.index), kTypeString);
          Invoke(ctx, base, view, kScreen + ".PlayPartTypeToggleSound", {category.s.c_str()});
        }
      }
      return 0;
    }
    return 0;
  }

  // Move the highlight to the clicked tab within one poll. The highlight
  // callback schedules the list rebuild; finish it once the destination
  // is selected. The native LT/RT handlers keep their own timing.
  void ShopTick(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    if (pending_tab < 0 || pending_tab_view != view) return;
    const std::string group = kScreen + ".mWeaponTypeHighlightGroup";
    if (Number(ctx, base, view, kScreen + ".mCurrentMode", -1) != 0 ||
        !IsTrue(Invoke(ctx, base, view, Control(group, pending_tab) + ".isEnabled", {})))
    {
      pending_tab = -1;
      return;
    }
    const std::string selection = kScreen + ".mWeaponTypeSelection";
    if (!pending_tab_rebuild)
    {
      if (ShopBusy(ctx, base, view))
        return;
      if (Number(ctx, base, view, selection) == pending_tab ||
          !StepGroupTo(ctx, base, view, group, selection, pending_tab))
      {
        pending_tab = -1;
        return;
      }
      pending_tab_rebuild = true;
      Invoke(ctx, base, view, kScreen + ".playSound", {"Play_WC_Scroll_Weapon_Class"});
    }
    if (Number(ctx, base, view, selection) == pending_tab)
    {
      const Value timer = GetVariable(ctx, base, view, kScreen + ".mWeaponTypeTimeout");
      if (timer.type != kTypeUndefined && timer.type != kTypeNull)
        Invoke(ctx, base, view, kScreen + ".highlightWeapon", {});
      pending_tab = -1;
    }
  }

  // The wheel on the parts (mode 1) scrolls them; on the categories, and
  // anywhere else, it is up / down as the pad's (shooter_keys.cpp).
  bool ShopWheelScrollsParts(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    if (Number(ctx, base, view, kScreen + ".mCurrentMode", 0.0) != 1.0 ||
        IsTrue(GetVariable(ctx, base, view, kScreen + ".mInFreeCamMode")) ||
        IsTrue(GetVariable(ctx, base, view, kScreen + ".mContextualHelpVisible")))
    {
      return false;
    }
    return GroupItemAt(ctx, base, view, kScreen + ".mPartCategoryHighlightGroup", x, y) < 0;
  }

  // The guns (mode 0): a wheel notch scrolls the list one row (dir -1 up, 1
  // down) and the highlight stays on the gun selected while it is in view,
  // as a PC list does - the pad's up / down move the highlight instead. The
  // list scrolls by the pad's handler (localKeyDownHandler, Shared_KeyMapping
  // UP 38 / DOWN 40: the scroll's onEnterFrame, sound, unhighlight): the
  // highlight is put on the row the handler scrolls at, the end of the
  // list, for the call, then on the row the gun goes to. The handler
  // highlights it when the scroll ends. False if the list does not scroll.
  bool ShopScrollGuns(PPCContext &ctx, uint8_t *base, uint32_t view, int dir)
  {
    if (GetVariable(ctx, base, view, kScreen + ".mWeaponsScrollList").type == kTypeUndefined ||
        !IsTrue(Invoke(ctx, base, view, kScreen + ".mWeaponsScrollList.canScroll", {dir})))
    {
      return false;
    }
    int shown = int(Number(ctx, base, view, "_global.G01_WeaponCustomization.kNumWeaponsDisplayed", 7.0));
    const std::string spot_var = kScreen + ".mWeaponsScrollListSpotIndex";
    int spot = int(Number(ctx, base, view, spot_var, 0.0));
    SetNumber(ctx, base, view, spot_var, dir < 0 ? 0 : shown - 1);
    Invoke(ctx, base, view, kScreen + ".localKeyDownHandler", {dir < 0 ? 38 : 40, 0});
    if (!IsTrue(GetVariable(ctx, base, view, kScreen + ".mWeaponsScrollListWasScrolling")) &&
        !IsTrue(Invoke(ctx, base, view, kScreen + ".mWeaponsScrollList.isScrolling", {})))
    {
      SetNumber(ctx, base, view, spot_var, spot); // the handler did not take it
      return false;
    }
    SetNumber(ctx, base, view, spot_var, std::clamp(spot - dir, 0, shown - 1));
    return true;
  }

  // The gun's picture (the render target behind the lists): a drag from it
  // turns the gun.
  Target FindTarget(PPCContext &ctx, uint8_t *base, const Movie &m, int32_t x, int32_t y)
  {
    if (m.name == kStandardPopup)
    {
      return PopupTarget(ctx, base, m.view, x, y);
    }
    bool shop = IsShop(m);
    if (shop && !IsTrue(GetVariable(ctx, base, m.view, kScreen + ".mInFreeCamMode")))
    {
      // The shop's own items first: the helpbar's clip spans the tabs. But
      // the LT / RT icons on either side of the tabs (the first tab's box
      // covers LT) step the tab as the pad's triggers.
      const std::string helpbar = kScreen + ".mScreen.helpbar";
      for (size_t n = 0; n < kShopHelpbar.size(); ++n)
      {
        const std::string icon = helpbar + ".helpbarbutton" + std::to_string(n);
        if ((kShopHelpbar[n] == kLeftTrigger || kShopHelpbar[n] == kRightTrigger) &&
            IsTrue(GetVariable(ctx, base, m.view, helpbar + "._visible")) &&
            IsTrue(GetVariable(ctx, base, m.view, icon + "._visible")) && HitTest(ctx, base, m.view, icon, x, y))
        {
          Target t;
          t.id = kHelpbarId + int(n);
          t.click = kShopHelpbar[n];
          return t;
        }
      }
      Target own = ShopTarget(ctx, base, m.view, x, y);
      if (own.id >= 0)
      {
        return own;
      }
    }
    const auto &helpbar_buttons =
        shop ? (IsTrue(GetVariable(ctx, base, m.view, kScreen + ".mInFreeCamMode")) ? kShopFreeCamHelpbar : kShopHelpbar)
        : m.name == kMainMenu ? kMainHelpbar
        : m.name == "AO3Screens.F18_OnlineCampaignLobby" ? kLobbyHelpbar : kHelpbarButtons;
    Target t = HelpbarTarget(ctx, base, m.view, x, y, helpbar_buttons);
    if (t.id >= 0)
    {
      return t;
    }
    if (m.name == "AO3Screens.F06_VideoSettings" || m.name == "AO3InGameScreens.G10_VideoSettings")
    {
      const std::string meter = kScreen + ".mScreen.mMenuItem0_mc.optionsMeter_mc";
      if (IsTrue(Invoke(ctx, base, m.view, meter + ".hitTest", {x, y, 0})))
      {
        const auto local_x = Number(ctx, base, m.view, meter + "._xmouse");
        const auto width = Number(ctx, base, m.view, meter + "._width");
        return Target{kHelpbarId + 4, local_x < width * 0.5 ? uint32_t(kButtonLeft) : uint32_t(kButtonRight)};
      }
    }
    if (ExitActive(m) && HitTest(ctx, base, m.view, g_exit.clip + ".moveable", x, y))
    {
      t = Target{};
      t.id = kExitId;
      t.click = kButtonA;
      return t;
    }
    if (shop)
    {
      return ShopTarget(ctx, base, m.view, x, y);
    }
    if (m.name == "AO3Screens.F13_Save")
    {
      return SaveTarget(ctx, base, m.view, x, y);
    }
    if (m.name == "AO3Screens.F12_Appearance")
    {
      return AppearanceTarget(ctx, base, m.view, x, y);
    }
    if (m.name == "AO3Screens.F15_CharacterSelection")
    {
      return CharacterTarget(ctx, base, m.view, x, y);
    }
    return DefaultTarget(ctx, base, m, x, y);
  }

  // The cursor came onto the item, or clicks it: the pad buttons to press
  // now (0 for none).
  uint32_t PointAt(PPCContext &ctx, uint8_t *base, const Movie &m, Target &t, bool click)
  {
    if (t.id >= kHelpbarId && t.id < kHelpbarId + int(kShopHelpbar.size()))
    {
      return 0;
    }
    if (t.id == kExitId)
    {
      ExitHighlight(ctx, base, m.view, true);
      return 0;
    }
    if (IsShop(m))
    {
      return PointShop(ctx, base, m.view, t, click);
    }
    if (m.name == "AO3Screens.F13_Save")
    {
      PointSave(ctx, base, m.view, t);
    }
    else if (m.name == "AO3Screens.F12_Appearance")
    {
      PointAppearance(ctx, base, m.view, t, click);
    }
    else if (m.name == "AO3Screens.F15_CharacterSelection")
    {
      return PointCharacter(ctx, base, m.view, t);
    }
    else
    {
      PointDefault(ctx, base, m.view, t);
    }
    return 0;
  }

  // --- The cursor ---------------------------------------------------------

  // The cursor on the picture: u, v from 0 to 1; false when it is off the
  // picture or the window is not in front.
  struct Cursor
  {
    float u, v;
  };

  HWND GameWindow() { return g_window ? static_cast<HWND>(g_window->GetNativeWindowHandle()) : nullptr; }

  bool GameInFront()
  {
    HWND hwnd = GameWindow();
    return hwnd && GetForegroundWindow() == hwnd;
  }

  bool CursorOnPicture(Cursor &c)
  {
    HWND hwnd = GameWindow();
    // Under a port window the cursor is the window's (perf_host.cpp).
    if (!GameInFront() || ao2::menu::IsOpen())
    {
      return false;
    }
    POINT p;
    RECT r;
    if (!GetCursorPos(&p) || !ScreenToClient(hwnd, &p) || !GetClientRect(hwnd, &r) || r.right <= 0 || r.bottom <= 0)
    {
      return false;
    }
    // The frame is letterboxed into the window when their shapes differ.
    float gw = float(ao2::aspect::GuestWidth()), gh = float(ao2::aspect::GuestHeight());
    float sw = float(r.right), sh = float(r.bottom);
    float scale = std::min(sw / gw, sh / gh);
    float vw = std::floor(gw * scale), vh = std::floor(gh * scale);
    if (vw < 1 || vh < 1)
      return false;
    c.u = (float(p.x) - std::floor((sw - vw) * 0.5f)) / vw;
    c.v = (float(p.y) - std::floor((sh - vh) * 0.5f)) / vh;
    return c.u >= 0.0f && c.u < 1.0f && c.v >= 0.0f && c.v < 1.0f;
  }

  // ao2_menu_mouse_test_file: the cursor from that file (read every 200 ms);
  // a click each time its counter goes up (taken when `can_click`: the last
  // one let go), wheel notches as its wheel counter moves, the left button
  // held while its last number is 1.
  bool TestCursor(Cursor &c, bool can_click, bool &click, int &wheel, bool &held)
  {
    static std::string path = REXCVAR_GET(ao2_menu_mouse_test_file);
    static uint32_t next_read = 0;
    static float x = -1.0f, y = -1.0f;
    static int clicks = -1, pending = 0, wheels = 0, pending_wheel = 0, hold = 0;
    if (path.empty())
    {
      return false;
    }
    if (int32_t(GetTickCount() - next_read) >= 0)
    {
      next_read = GetTickCount() + 200;
      if (FILE *f = std::fopen(path.c_str(), "r"))
      {
        int n = 0, w = wheels, h = 0;
        int got = std::fscanf(f, "%f %f %d %d %d", &x, &y, &n, &w, &h);
        if (got >= 2)
        {
          pending += clicks >= 0 && n > clicks ? n - clicks : 0;
          clicks = n;
          pending_wheel += clicks >= 0 && got >= 4 ? w - wheels : 0;
          wheels = got >= 4 ? w : wheels;
          hold = got >= 5 ? h : 0;
        }
        std::fclose(f);
      }
    }
    if (x < 0.0f || y < 0.0f)
    {
      return false;
    }
    c.u = x / float(ao2::aspect::GuestWidth());
    c.v = y / float(ao2::aspect::GuestHeight());
    click = can_click && pending > 0;
    pending -= click;
    wheel = pending_wheel;
    pending_wheel = 0;
    held = hold != 0;
    return true;
  }

  bool g_menu = false; // the cursor is the menus'
  std::atomic<int> g_shop_owner{-1};  // the player (0 or 1) whose shop is up, -1 none / not known

  // The player (ControllerId 0 or 1) whose shop is up: the local player whose
  // AO2PlayerController's WeaponCustomizationManager has a CustomizationMovie
  // (only the shop's player has a manager with one; the movie is matched to
  // the shop's when it can be). -1 if none or both.
  int FindShopOwner(const uint8_t *base, uint32_t shop_object)
  {
    static uint32_t pc_class = 0;
    static int32_t manager_at = -1, movie_at = -1;
    if (!pc_class)
    {
      pc_class = ao2::ue3::FindClass(base, "AO2PlayerController");
    }
    if (manager_at < 0)
    {
      manager_at = ao2::ue3::PropertyOffset(base, "AO2PlayerController", "WeaponCustomizationManager", true);
    }
    if (movie_at < 0)
    {
      movie_at = ao2::ue3::PropertyOffset(base, "AO3WeaponCustomizationManager", "CustomizationMovie", true);
    }
    if (!pc_class || manager_at < 0 || movie_at < 0)
    {
      return -1;
    }
    uint32_t engine = LoadU32(base, ao2::guest::kEngine);
    uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
    int32_t count = players ? std::min(int32_t(LoadU32(base, engine + 824)), 4) : 0;
    int owner = -1, exact = -1, owners = 0, matches = 0;
    for (int32_t i = 0; i < count; ++i)
    {
      uint32_t player = LoadU32(base, players + i * 4);
      if (!ao2::ue3::IsLive(base, player))
        continue;
      uint32_t id = LoadU32(base, player + 96);
      uint32_t pc = LoadU32(base, player + 64);
      if (id > 1 || !pc || !ao2::ue3::IsLive(base, pc) || !ao2::ue3::IsA(base, pc, pc_class))
      {
        continue;
      }
      uint32_t manager = LoadU32(base, pc + uint32_t(manager_at));
      uint32_t movie = manager && ao2::ue3::IsLive(base, manager) ? LoadU32(base, manager + uint32_t(movie_at)) : 0;
      if (movie)
      {
        owner = int(id);
        ++owners;
        if (movie == shop_object)
        {
          exact = int(id);
          ++matches;
        }
      }
    }
    return matches == 1 ? exact : owners == 1 ? owner : -1;
  }
  void SetMenuMode(bool menu)
  {
    if (menu == g_menu)
    {
      return;
    }
    g_menu = menu;
    // rexruntime.dll's rex_input_set_mouse_look: the driver lets the cursor go
    // or captures it again (nothing with a runtime without it).
    using Fn = void (*)(uint32_t);
    static Fn set_mouse_look = []() -> Fn {
      HMODULE runtime = GetModuleHandleW(L"rexruntime.dll");
      return runtime ? reinterpret_cast<Fn>(GetProcAddress(runtime, "rex_input_set_mouse_look")) : nullptr;
    }();
    if (set_mouse_look)
    {
      set_mouse_look(menu ? 0 : 1);
    }
    if (menu && g_window)
    {
      rex::ui::Window *window = g_window;
      window->app_context().CallInUIThreadDeferred(
          [window]() { window->SetCursorVisibility(rex::ui::Window::CursorVisibility::kVisible); });
    }
    Logf("menu mode %d (mouse look switch %s)\n", int(menu), set_mouse_look ? "found" : "missing");
  }

  bool g_left = false, g_right = false;   // the mouse buttons as last seen
  // A click that came with a move: the movie's _xmouse is the old place until
  // it advances, so the click is taken a poll later, where the cursor is.
  bool g_click_deferred = false;
  bool g_move_pending = false;          // a move the movie has not shown in _xmouse yet
  uint32_t g_move_time = 0;             // GetTickCount of that move
  double g_seen_x = -1e9, g_seen_y = -1e9; // _xmouse / _ymouse as last seen up to date
  uint32_t g_seen_movie = 0;            // the movie they are of
  constexpr uint32_t kClickWaitMs = 150;
  int g_test_up = 0;                      // polls until a test click is let go
  bool g_esc = false, g_esc_menu = false; // Esc as last seen, and whether a menu was up when it was pressed
  float g_last_u = -1.0f, g_last_v = -1.0f;
  std::string g_last_movies;
  constexpr uint32_t kClickHoldMs = 50;
  uint32_t g_back_until = 0, g_back_owner = 0;
  uint32_t g_click_until = 0;
  uint32_t g_click_owner = 0;
  uint32_t g_click_buttons = 0; // and kLeftTrigger / kRightTrigger
  int g_hover = -1;           // the item under the cursor (Target.id)
  uint32_t g_hover_movie = 0; // in this GFxMovie
  uint32_t g_settle_until = 0; // the items under the cursor are looked at until then (GetTickCount)
  uint32_t g_point_time = 0;   // when the cursor last pointed at an item (PointAt)
  bool g_shop_parts_wheel = false;     // the wheel scrolls the shop's parts (WheelButton)
  bool g_shop_on_categories = false;   // the cursor on the shop's part categories, as last looked at
  std::atomic<uint16_t> g_wheel_up{0}, g_wheel_down{0}; // WheelButton
  bool g_dragging = false;              // the right stick is a drag this poll
  int16_t g_drag_x = 0, g_drag_y = 0;
  bool g_shop_zoom_wheel = false;       // the wheel zooms the shop's free camera (TakeWheel; game thread)
  int g_zoom_notches = 0;               // notches not yet zoomed: - in, + out
  int g_zoom_dir = 0;                   // the left stick's Y sign while zooming
  uint32_t g_zoom_until = 0;            // GetTickCount the notch's zoom ends
  bool g_zooming = false;               // the left stick is a zoom this poll
  constexpr uint32_t kZoomMs = 90;
  int g_last_click_item = -1;          // the item of the last click (Target.id), for a double click
  uint32_t g_last_click_movie = 0, g_last_click_time = 0;
  bool g_shop_gun_wheel = false;        // the wheel scrolls the shop's guns (TakeWheel; game thread)
  int g_shop_gun_notches = 0;           // notches not yet scrolled: - up, + down

  void StoreU16(uint8_t *p, uint16_t v)
  {
    p[0] = uint8_t(v >> 8);
    p[1] = uint8_t(v);
  }
} // namespace

namespace ao2::menumouse
{
  void Attach(rex::ui::Window *window) { g_window = window; }

  bool MenuUp() { return ao2::mp::IsVersus() ? mp_ui::MenuVisible() : g_screen_up.load(std::memory_order_acquire); }

  int ShopOwner() { return g_shop_owner.load(std::memory_order_relaxed); }

  bool CampaignOnTop() { return g_campaign_top.load(std::memory_order_relaxed); }

  bool MovieNamed(const uint8_t *base, uint32_t movie, std::string_view name)
  {
    const uint32_t data = LoadU32(base, movie + kScreenName);
    const uint32_t count = LoadU32(base, movie + kScreenName + 4);
    return data && count == name.size() + 1 &&
           std::string_view(reinterpret_cast<const char *>(base + data), name.size()) == name;
  }

  bool IsMenuMovie(const uint8_t *base, uint32_t movie)
  {
    return base[movie + kMovieType] == kMovieTypeScreen || MovieNamed(base, movie, kStandardPopup) ||
           MovieNamed(base, movie, kMoralityChoice);
  }

  std::vector<MovieView> MovieViews(const uint8_t *base)
  {
    std::vector<MovieView> views;
    for (Movie &m : Movies(base))
    {
      views.push_back({m.view, std::move(m.name)});
    }
    return views;
  }

  std::string TopScreen()
  {
    std::lock_guard lock(g_top_mutex);
    return g_top_name;
  }

  bool ScreenUp(uint64_t *polled)
  {
    *polled = g_screen_polled.load(std::memory_order_relaxed);
    return g_screen_up.load(std::memory_order_relaxed);
  }

  void PlayerOnePoll(PPCContext &ctx, uint8_t *base, uint32_t state)
  {
    if (std::this_thread::get_id() != g_game_thread.load(std::memory_order_relaxed))
    {
      return;
    }
    std::vector<Movie> movies = Movies(base);
    const Movie *top = TopMenu(movies);
    bool campaign = top && top->name == kCampaignMenu;
    g_campaign_top.store(campaign, std::memory_order_relaxed);
    // Player 1 is polled even with two gamepads or an idle player 2.
    // Publish the owner before the renderer sees the new menu.
    {
      const int owner = top && IsShop(*top) && ao2::split::Playing() ? FindShopOwner(base, top->object) : -1;
      if (owner != g_shop_owner.exchange(owner, std::memory_order_relaxed) && owner >= 0)
      {
        REXLOG_INFO("split_join: the shop is player {}'s", owner + 1);
      }
    }
    g_screen_up.store(top != nullptr, std::memory_order_release);
    g_screen_polled.store(GetTickCount64(), std::memory_order_relaxed);
    {
      std::lock_guard lock(g_top_mutex);
      g_top_name = top ? top->name : std::string();
    }
    static bool radio_screen = false, radio_playing = false;
    const bool in_radio_screen = top && top->name.ends_with(".G06_Collectables");
    const bool playing_radio = in_radio_screen &&
                               IsTrue(GetVariable(ctx, base, top->view, kScreen + ".mRadioIsPlaying"));
    if ((radio_screen && !in_radio_screen) || (radio_playing && !playing_radio))
      ao2::subs::RadioPlaybackStopped();
    radio_screen = in_radio_screen;
    radio_playing = playing_radio;
    ao2::split::OnTopScreen(top && (top->name == kMainMenu || top->name == kCampaignMenu),
                            top && top->name == "AO3Screens.F13_Save");
    // Both players have their devices and player 2 is signed in: what
    // F02_Campaign's AssignP2ControllerInputHandler does on player 2's A
    // (the screen's ASSIGN_P2_CONTROLLER state, its "Player 2, press A to
    // join" prompt, is never entered): player 2's controller to the game,
    // split-screen mode, on to the save screen.
    if (ao2::split::StartDue(campaign))
    {
      uint32_t view = top->view;
      // SetControllerId(player 1 = the second player, controller id): the
      // handler's ExternalInterface.call("SetControllerId", 1, controllerId).
      // With the id left out player 2 got controller 0, player 1's, and the
      // game took it for a profile change (back to the title screen).
      Value set = Invoke(ctx, base, view, "flash.external.ExternalInterface.call", {"SetControllerId", 1, 1});
      REXLOG_INFO("split_join: SetControllerId(1, 1): {}", Describe(set));
      Invoke(ctx, base, view, kScreen + ".mMap.setValue", {"gameMode", "splitscreen"});
      Invoke(ctx, base, view, kScreen + ".goToScreen", {"AO3Screens.F13_Save"});
      ao2::split::Started();
    }
    // Player 1 without the keyboard (split-screen devices given): their A on
    // the split-screen item opens the window again. With the keyboard it is
    // OnPadPoll's.
    static bool prev = false, held = false;
    uint8_t *p = base + state;
    bool a = (p[4] & 0x10) != 0;
    bool edge = a && !prev;
    prev = a;
    if (ao2::mouse::KeyboardUser() == 0)
    {
      held = false;
      return;
    }
    if (edge && campaign && !ao2::menu::IsOpen() && CampaignSplitPress(ctx, base, top->view))
    {
      held = true;
    }
    if (held)
    {
      held = a;
      p[4] = uint8_t(p[4] & ~0x10);
    }
  }

  uint16_t WheelButton(bool up)
  {
    return (up ? g_wheel_up : g_wheel_down).load(std::memory_order_relaxed);
  }

  bool TakeWheel(bool up)
  {
    if (!(g_shop_gun_wheel || g_shop_zoom_wheel) ||
        std::this_thread::get_id() != g_game_thread.load(std::memory_order_relaxed))
    {
      return false;
    }
    int &notches = g_shop_gun_wheel ? g_shop_gun_notches : g_zoom_notches;
    notches = std::clamp(notches + (up ? -1 : 1), -3, 3);
    return true;
  }

  void GameThreadTick() { g_game_thread.store(std::this_thread::get_id(), std::memory_order_relaxed); }

  void OnPadPoll(PPCContext &ctx, uint8_t *base, uint32_t state)
  {
    // The game also polls the pad on other threads (a pool thread, seen
    // leaving the shop: its purchase is saved). Scaleform is not thread-safe:
    // a movie read or sent a mouse event there while the game thread advances
    // it (the shop closing, its objects freed) ended in a pure virtual call
    // (R6025, exit -> KeBugCheck). The movies are only touched on the game
    // thread; another thread's poll gets the pad as it is.
    std::thread::id game_thread = g_game_thread.load(std::memory_order_relaxed);
    if (std::this_thread::get_id() != game_thread)
    {
      static std::atomic<bool> logged{false};
      if (game_thread != std::thread::id{} && !logged.exchange(true))
      {
        Logf("pad poll on another thread: the menus are left alone there\n");
      }
      return;
    }
    uint8_t *p = base + state;
    uint16_t buttons = uint16_t((p[4] << 8) | p[5]);
    bool changed = false;
    auto store_buttons = [&]() {
      if (ctx.r3.u32 != 0)
      {
        // No real pad: a connected, idle one.
        std::memset(p, 0, 16);
        ctx.r3.u64 = 0;
      }
      p[4] = uint8_t(buttons >> 8);
      p[5] = uint8_t(buttons);
    };

    std::vector<Movie> movies = Movies(base);
    TrackPopup(movies);
    const Movie *top_menu = TopMenu(movies);
    bool menu = top_menu != nullptr;
    const bool shop = top_menu && IsShop(*top_menu);
    // HUD movies leave the mouse in aim mode. A real screen takes the cursor
    // even if the game continues to update the camera under it.
    if (!shop) pending_tab = -1;
    bool split_shop = shop && ao2::split::Playing();
    bool playing = ao2::mouse::PlayerInControl() && !menu;
    if (ao2::split::Playing())
    {
      static bool logged_menu = false, logged_playing = false;
      if (menu != logged_menu || playing != logged_playing)
      {
        std::string names;
        for (const Movie &m : movies)
        {
          if (IsMenu(m))
          {
            names += (names.empty() ? "" : ", ") + m.name;
          }
        }
        REXLOG_INFO("split_join: menu screens [{}], keyboard player's camera {}{}", names,
                    ao2::mouse::PlayerInControl() ? "turning" : "still", split_shop ? " (the shop: a menu)" : "");
        logged_menu = menu;
        logged_playing = playing;
      }
    }
    menu = menu && !playing && REXCVAR_GET(ao2_menu_mouse);
    if (REXCVAR_GET(ao2_menu_mouse_debug))
    {
      std::string names;
      for (const Movie &m : movies)
      {
        char line[160];
        std::snprintf(line, sizeof(line), "%s(type %u, %.0fx%.0f, mice %u) ", m.name.c_str(), m.type, m.width,
                      m.height, LoadU32(base, m.view + kMouseCount));
        names += line;
      }
      names += playing ? "[playing]" : "";
      if (names != g_last_movies)
      {
        Logf("movies: %s\n", names.c_str());
        g_last_movies = names;
      }
    }

    if (!movies.empty())
    {
      Probe(ctx, base, movies.back().view);
    }

    bool front = GameInFront();
    // Esc in the menus is back (B), whatever it is bound to (Start, the
    // pause menu). Decided when it is pressed: the Esc that opened the pause
    // menu stays Start until let go.
    bool esc = front && ao2::menu::KeyHeld(VK_ESCAPE);
    if (esc && !g_esc)
    {
      g_esc_menu = menu;
    }
    g_esc = esc;
    if (esc && g_esc_menu)
    {
      buttons = uint16_t((buttons & ~kButtonStart) | kButtonB);
      changed = true;
    }

    SetMenuMode(menu);
    // The main menu's exit item (see "The exit item"): on top, made and fed
    // the pad's presses.
    if (menu && top_menu && top_menu->name == kTitleScreen)
    {
      UpdateTitlePrompt(ctx, base, *top_menu);
    }
    bool strip_main_stick = false;
    if (menu && top_menu && top_menu->name == kMainMenu)
    {
      ExitTick(ctx, base, *top_menu);
      int16_t ly = int16_t(uint16_t(p[10] << 8 | p[11]));
      uint16_t kept = ExitKeys(ctx, base, *top_menu, buttons, ly, strip_main_stick);
      changed = changed || kept != buttons;
      buttons = kept;
    }
    else
    {
      g_prev_pad = buttons;
      g_main_direction = 0;
    }
    for (const Movie &m : movies)
    {
      if (IsShop(m) && !playing)
      {
        ShopTick(ctx, base, m.view);
      }
    }
    bool left = front && ao2::menu::KeyHeld(VK_LBUTTON);
    bool right = front && ao2::menu::KeyHeld(VK_RBUTTON);
    // The port's settings in the options menu (menu_settings.cpp).
    {
      bool up = top_menu != nullptr;
      ao2::menusettings::Tick(ctx, base, up ? top_menu->object : 0, up ? top_menu->view : 0,
                              up ? top_menu->name : std::string(), left);
    }
    if (menu)
    {
      Cursor cursor;
      bool test_click = false, test_held = false;
      int test_wheel = 0;
      // A test click is held for a few polls, then let go for one at least.
      bool test = TestCursor(cursor, g_test_up == 0 && !g_left, test_click, test_wheel, test_held);
      bool on = test || CursorOnPicture(cursor);
      // F01 fits a centered 16:9 movie inside the presented frame. Reject
      // clicks in its bars before consulting the movie's delayed _xmouse.
      static MenuViewport previous_viewport;
      const auto viewport = ReadMenuViewport(base, top_menu->view);
      const bool changed_viewport = previous_viewport != viewport;
      previous_viewport = viewport;
      if (on && top_menu->name == kMainMenu)
        on = viewport.Contains(cursor.u * top_menu->width, cursor.v * top_menu->height);
      // A click awaiting Scaleform belongs to the old movie and geometry.
      static uint32_t previous_movie = 0;
      const bool changed_movie = previous_movie != top_menu->object;
      if (changed_viewport || changed_movie)
      {
        previous_movie = top_menu->object;
        g_back_until = g_click_until = 0;
        g_last_u = g_last_v = -1.0f;
        g_click_deferred = false;
        g_last_click_item = -1;
      }
      if (test)
      {
        if (test_click)
        {
          g_test_up = 3;
        }
        left = g_test_up > 0 || test_held;
        g_test_up -= g_test_up > 0;
        for (; test_wheel != 0; test_wheel -= test_wheel > 0 ? 1 : -1)
        {
          TakeWheel(test_wheel < 0);
        }
      }
      static uint32_t last_width = 0, last_height = 0;
      const uint32_t width = ao2::aspect::GuestWidth(), height = ao2::aspect::GuestHeight();
      const bool changed_frame = width != last_width || height != last_height;
      last_width = width;
      last_height = height;
      bool moved = on && (changed_frame || changed_viewport || top_menu->object != g_seen_movie ||
                          std::fabs(cursor.u - g_last_u) + std::fabs(cursor.v - g_last_v) > 0.0005f);
      float drag_u = on && g_last_u >= 0.0f ? cursor.u - g_last_u : 0.0f;
      float drag_v = on && g_last_u >= 0.0f ? cursor.v - g_last_v : 0.0f;
      if (on)
      {
        g_last_u = cursor.u;
        g_last_v = cursor.v;
      }
      else
      {
        g_move_pending = g_click_deferred = false;
        g_last_u = g_last_v = -1.0f;
      }
      const Movie *screen = on ? top_menu : nullptr;
      if (screen)
      {
        float x = g_last_u * screen->width, y = g_last_v * screen->height;
        if (moved)
        {
          SendMouse(ctx, base, *screen, kEventMouseMove, x, y);
        }
        // The left button is not sent: the movies have no mouse handlers
        // (clicks are made here), and Scaleform itself took a held button
        // over a text field as a text selection.
        if (left != g_left)
        {
          Logf("%s at %.0f %.0f in %s\n", left ? "down" : "up", x, y, screen->name.c_str());
        }
      }
      if (moved)
      {
        g_settle_until = GetTickCount() + 200;
      }
      bool settling = int32_t(g_settle_until - GetTickCount()) > 0;
      // A move is seen by the movie (its _xmouse / _ymouse) only once it
      // advances - the pad is polled more often than that. Until then a click
      // waits for the new position so it cannot activate the item just left.
      if (moved)
      {
        g_move_pending = true;
        g_move_time = GetTickCount();
      }
      bool fresh_click = (left && !g_left) || g_click_deferred;
      g_click_deferred = false;
      if (screen && (settling || fresh_click || screen->object != g_hover_movie))
      {
        // The cursor on the stage, as the movie has it from the mouse moves
        // above (the stage is scaled into the viewport). It lags a move until
        // the movie advances: looked at again for a while after one.
        Value mx = GetVariable(ctx, base, screen->view, "_root._xmouse");
        Value my = GetVariable(ctx, base, screen->view, "_root._ymouse");
        if (screen->object != g_seen_movie && mx.type == kTypeNumber && my.type == kTypeNumber)
        {
          // The first look at this movie: where it has the cursor now is the
          // place a pending move has to leave.
          g_seen_movie = screen->object;
          g_seen_x = mx.n;
          g_seen_y = my.n;
        }
        else if (g_move_pending && mx.type == kTypeNumber && my.type == kTypeNumber &&
                 (mx.n != g_seen_x || my.n != g_seen_y))
        {
          g_move_pending = false;
        }
        if (!g_move_pending)
        {
          g_seen_x = mx.type == kTypeNumber ? mx.n : g_seen_x;
          g_seen_y = my.type == kTypeNumber ? my.n : g_seen_y;
        }
        else if (fresh_click)
        {
          g_click_deferred = GetTickCount() - g_move_time < kClickWaitMs;
          fresh_click = false;
        }
        int32_t x = mx.type == kTypeNumber ? int32_t(mx.n) : int32_t(g_last_u * screen->width);
        int32_t y = my.type == kTypeNumber ? int32_t(my.n) : int32_t(g_last_v * screen->height);
        // The port's items and rows first.
        bool port = ao2::menusettings::Mouse(ctx, base, screen->view, x, y, fresh_click);
        Target target = port ? Target{kPortId} : FindTarget(ctx, base, *screen, x, y);
        int item = target.id;
        if (IsShop(*screen))
        {
          g_shop_on_categories = !ShopWheelScrollsParts(ctx, base, screen->view, x, y);
        }
        bool click = fresh_click;
        // The second click on the same item within the system's double-click
        // time (the shop takes it as A).
        g_double_click = false;
        if (click)
        {
          uint32_t now = GetTickCount();
          g_double_click = item >= 0 && item == g_last_click_item && screen->object == g_last_click_movie &&
                           now - g_last_click_time <= GetDoubleClickTime();
          g_last_click_item = g_double_click ? -1 : item;
          g_last_click_movie = screen->object;
          g_last_click_time = now;
        }
        // A click points at its item again: the pad may have moved the
        // highlight since the cursor came onto it.
        uint32_t press = 0;
        bool retry = target.retry && GetTickCount() - g_point_time >= kRetryMs;
        if (target.retry)
        {
          g_settle_until = GetTickCount() + 200; // looked at until it took
        }
        if (item >= 0 && item != kPortId && (item != g_hover || screen->object != g_hover_movie || click || retry))
        {
          press = PointAt(ctx, base, *screen, target, click);
          g_point_time = GetTickCount();
          if (REXCVAR_GET(ao2_menu_mouse_debug))
          {
            Logf("hover item %d at %d %d in %s (selection %s)\n", item, x, y, screen->name.c_str(),
                 Describe(GetVariable(ctx, base, screen->view, kScreen + ".mCurrentSelection")).c_str());
          }
        }
        if (item != g_hover && item < 0)
        {
          Logf("hover %s at %d %d in %s\n", item == kNoItems ? "no items" : "nothing", x, y, screen->name.c_str());
        }
        g_hover = item;
        g_hover_movie = screen->object;
        // A click on an item presses its button (or the one pointing at it
        // pressed already); anywhere on the title screen ("press start") it
        // is A.
        bool title = screen->name == kTitleScreen;
        if (item == kPortId)
        {
          press = 0; // taken by menu_settings.cpp
        }
        else if (item == kExitId)
        {
          if (click)
          {
            AskQuit(ctx, base, screen->view);
          }
          press = 0;
        }
        else if (click && (item >= 0 || (item == kNoItems && title)))
        {
          press = item >= 0 && !press ? target.click : item >= 0 ? press : kButtonA;
        }
        if (press)
        {
          g_click_buttons = press;
          g_click_owner = screen->object;
          g_click_until = GetTickCount() + kClickHoldMs;
        }
      }
      if (!screen)
      {
        g_hover = -1;
        g_hover_movie = 0;
      }
      // The shop: the wheel on its parts scrolls them (left / right); a drag
      // turns the gun in the free camera (the right stick).
      g_shop_parts_wheel = false;
      g_shop_gun_wheel = false;
      g_shop_zoom_wheel = false;
      if (screen && IsShop(*screen))
      {
        bool free_cam = IsTrue(GetVariable(ctx, base, screen->view, kScreen + ".mInFreeCamMode"));
        bool help = IsTrue(GetVariable(ctx, base, screen->view, kScreen + ".mContextualHelpVisible"));
        double mode = Number(ctx, base, screen->view, kScreen + ".mCurrentMode", 0.0);
        g_shop_parts_wheel = !free_cam && !help && !g_shop_on_categories && mode == 1.0;
        g_shop_gun_wheel = !free_cam && !help && mode == 0.0;
        g_shop_zoom_wheel = free_cam;
        if (!g_shop_gun_wheel)
        {
          g_shop_gun_notches = 0;
        }
        else if (g_shop_gun_notches && !ShopBusy(ctx, base, screen->view))
        {
          int dir = g_shop_gun_notches < 0 ? -1 : 1;
          g_shop_gun_notches = ShopScrollGuns(ctx, base, screen->view, dir) ? g_shop_gun_notches - dir : 0;
        }
        // The wheel zooms in the free camera: its zoom is the left stick's Y
        // (W / S, + in), a notch holds it for kZoomMs.
        if (!free_cam)
        {
          g_zoom_notches = 0;
          g_zoom_until = 0;
        }
        else if (int32_t(g_zoom_until - GetTickCount()) <= 0 && g_zoom_notches)
        {
          g_zoom_dir = g_zoom_notches < 0 ? 1 : -1; // wheel up (-) zooms in
          g_zoom_notches += g_zoom_notches < 0 ? 1 : -1;
          g_zoom_until = GetTickCount() + kZoomMs;
        }
        g_zooming = free_cam && int32_t(g_zoom_until - GetTickCount()) > 0;
        // A drag turns the gun in the free camera. It turns at
        // FreeCamYaw/PitchPerSecond (AO3WeaponCustomizationManager: a quarter
        // turn a second at full stick) and ignores the stick under
        // FreeCamMinDeltaThreshold (0.2): a slow drag is lifted over it,
        // kDragFull viewport pixels a poll is full stick.
        if (free_cam && left && g_left)
        {
          constexpr float kDragFull = 24.0f, kDeadZone = 0.2f;
          auto stick = [](float pixels) {
            float s = std::clamp(pixels / kDragFull, -1.0f, 1.0f);
            if (std::fabs(s) < 0.01f)
            {
              return int16_t(0);
            }
            s = std::copysign(kDeadZone + (1.0f - kDeadZone) * std::fabs(s), s);
            return int16_t(s * 32767.0f);
          };
          g_drag_x = stick(drag_u * screen->width);
          g_drag_y = stick(-drag_v * screen->height);
          g_dragging = true;
        }
      }
      else
      {
        g_shop_gun_notches = 0;
        g_zoom_notches = 0;
        g_zooming = false;
      }
      if (screen && right && !g_right)
      {
        g_back_owner = screen->object;
        g_back_until = GetTickCount() + kClickHoldMs;
      }
      // The mouse buttons are bound to the triggers (fire, aim): not here.
      if (left || right)
      {
        p[6] = p[7] = 0;
      }
    }
    else
    {
      g_last_u = g_last_v = -1.0f;
      g_back_until = g_click_until = 0;
      g_move_pending = g_click_deferred = false;
      g_last_click_item = -1;
      g_seen_movie = 0;
      g_click_owner = 0;
      g_hover = -1;
      g_hover_movie = 0;
      g_shop_parts_wheel = false;
      g_shop_gun_wheel = false;
      g_shop_gun_notches = 0;
      g_shop_zoom_wheel = false;
      g_zoom_notches = 0;
      g_zooming = false;
    }
    g_wheel_up.store(g_shop_parts_wheel ? kButtonLeft : 0, std::memory_order_relaxed);
    g_wheel_down.store(g_shop_parts_wheel ? kButtonRight : 0, std::memory_order_relaxed);
    bool dragging = g_dragging;
    g_dragging = false;
    changed = changed || dragging || g_zooming;
    g_left = left;
    g_right = right;
    const uint32_t now = GetTickCount();
    if (top_menu && top_menu->object == g_back_owner && g_back_until && int32_t(g_back_until - now) > 0)
    {
      buttons |= kButtonB;
      changed = true;
    }
    uint32_t click = 0;
    if (top_menu && top_menu->object == g_click_owner && g_click_until && int32_t(g_click_until - now) > 0)
    {
      click = g_click_buttons;
      buttons |= uint16_t(click);
      changed = true;
    }
    // F01 button IDs 1 and 2 use resizableRight_(ID + 3).
    const auto confirmed = g_mp_confirmed.exchange(ConfirmedMode::None);
    if (confirmed != ConfirmedMode::None)
    {
      // F01 can still be inactive after PopupClosed. TU3 LoadMultiplayer
      // only reads r4 (0 = Versus, 1 = Extraction) and sets the launch flags.
      ao2::guest::Call(ctx, base, 0x824BBEE0, ao2::guest::ScratchStack(ctx), 0,
                       confirmed == ConfirmedMode::Extraction);
      g_a_held = true;
    }
    {
      bool a = (buttons & kButtonA) != 0;
      if (confirmed == ConfirmedMode::None && a && !g_versus_a && !g_popup.open && top_menu &&
          top_menu->name == kMainMenu && !g_exit.highlighted)
      {
        int sel = int(Number(ctx, base, top_menu->view, kScreen + ".mCurrentSelection", -1.0));
        Value holder = GetVariable(ctx, base, top_menu->view,
                                   Control(kScreen + ".mHighlightGroup", sel) + ".mView.mClip._parent._name",
                                   kTypeString);
        if (sel >= 0 && holder.type == kTypeString && (holder.s == "resizableRight_4" || holder.s == "resizableRight_5"))
        {
          g_a_held = true;
          g_click_until = 0;
          if (ao2::mp::Available())
          {
            AskMultiplayer(ctx, base, top_menu->view, holder.s == "resizableRight_5");
          }
          else if (REXCVAR_GET(ao2_game_popups))
          {
            OpenGamePopup(ctx, base, top_menu->view, ao2::mp::VersusPopupTitle(), ao2::mp::VersusPopupMessage(),
                          1 /* PopupType_Ok */, kVersusPopupId, ao2::mp::ShowVersusNotice, nullptr);
          }
          else
          {
            ao2::mp::ShowVersusNotice();
          }
        }
      }
      // Campaign Mode's split-screen item: the port's window, where each
      // player picks their device, comes first (split_join.cpp). The item is
      // known by its label (the group's order is not the screen's).
      // Only player 1's press: with the keyboard in player 2's hands this is
      // their poll (their A answers the game's join prompt); player 1's
      // gamepad goes through PlayerOnePoll then.
      if (a && !g_versus_a && !g_popup.open && top_menu && top_menu->name == kCampaignMenu &&
          ao2::mouse::KeyboardUser() == 0 && CampaignSplitPress(ctx, base, top_menu->view))
      {
        g_a_held = true;
      }
      g_versus_a = a;
      if (g_a_held)
      {
        g_a_held = a;
        buttons = uint16_t(buttons & ~kButtonA);
        changed = true;
      }
    }
    if (changed)
    {
      store_buttons();
    }
    if (strip_main_stick)
    {
      StoreU16(p + 10, 0);
    }
    // A click's trigger (the shop's helpbar: LT / RT).
    if (click & kLeftTrigger)
    {
      p[6] = 0xFF;
    }
    if (click & kRightTrigger)
    {
      p[7] = 0xFF;
    }
    if (dragging)
    {
      StoreU16(p + 12, uint16_t(g_drag_x));
      StoreU16(p + 14, uint16_t(g_drag_y));
    }
    if (g_zooming)
    {
      StoreU16(p + 10, uint16_t(int16_t(g_zoom_dir * 32767)));
    }
  }
} // namespace ao2::menumouse
