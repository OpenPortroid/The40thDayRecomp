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
#include "guest_call.h"
#include "log_files.h"
#include "mouse_aim.h"
#include "ue3_reflect.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(ao2_menu_mouse, true, "Input",
                    "The mouse in the menus: the cursor is shown, the menus take it as Scaleform's mouse, the "
                    "right button goes back");
REXCVAR_DEFINE_BOOL(ao2_menu_mouse_debug, false, "Debug", "Log the menus the mouse sees to menu_mouse.log");
REXCVAR_DEFINE_STRING(ao2_menu_mouse_test_file, "", "Debug",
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
  constexpr uint32_t kPlayerWidth = 0x14;    // FGFxMovie: viewport size
  constexpr uint32_t kPlayerHeight = 0x18;
  constexpr uint32_t kPlayerView = 0x34;     // FGFxMovie: GFxMovieView
  constexpr uint32_t kRootVtable = 0x8220F8A0; // GFxMovieRoot
  constexpr uint32_t kHandleEvent = 140;     // GFxMovieView vtable: HandleEvent(const GFxEvent &)
  constexpr uint32_t kMouseCount = 2488;     // GFxMovieRoot: mice taken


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
      uint32_t player = LoadU32(base, o + kMoviePlayer);
      if (!view || (view & 3) || LoadU32(base, view) != kRootVtable)
      {
        continue;
      }
      Movie m;
      m.object = o;
      m.view = view;
      m.width = float(LoadU32(base, player + kPlayerWidth));
      m.height = float(LoadU32(base, player + kPlayerHeight));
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

  // A menu is up: a movie that takes the mouse.
  bool IsMenu(const Movie &m)
  {
    return m.type == kMovieTypeScreen;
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
    StoreF32(base, event + 8, x);
    StoreF32(base, event + 12, y);
    uint32_t handle_event = LoadU32(base, LoadU32(base, m.view) + kHandleEvent);
    ao2::guest::Call(ctx, base, handle_event, stack, m.view, event);
  }

  // --- ActionScript ---------------------------------------------------------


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
    int hit = -1;
    int n = std::clamp(int(count.n), 0, 64);
    for (int i = 0; i < n; ++i)
    {
      // Shape hits; where two items' shapes overlap the later one (lower on
      // the screen) wins.
      if (HitTest(ctx, base, view, Control(group, i) + ".mView.mClip", x, y))
      {
        hit = i;
      }
    }
    if (hit >= 0 && (!IsTrue(Invoke(ctx, base, view, Control(group, hit) + ".isEnabled", {})) ||
                     !IsTrue(Invoke(ctx, base, view, Control(group, hit) + ".isVisible", {}))))
    {
      return -1;
    }
    return hit;
  }

  // Its "Highlighted" state makes the group highlight it.
  void HighlightControl(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &group, int i)
  {
    Invoke(ctx, base, view, Control(group, i) + ".setState", {"Highlighted", 1});
  }

    Value count = GetVariable(ctx, base, view, group + ".mControls.length");
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
    {
      return false;
    }
  // What the cursor is on: `id` an item (>= 0, one number per item of the
  // screen), -1 nothing, kNoItems a screen without items this knows; a click
  // on it presses `click`.
  struct Target
  {
    int id = -1;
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
  Target DefaultTarget(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y)
  {
    Target t;
    t.group = kScreen + ".mHighlightGroup";
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
    t.id = t.index;
    t.click = kButtonA;
    return t;
  }

  // Most screens also keep the index of the highlighted item (the one the
  // pad's left / right change, the one highlighted again when the screen
  // comes back) in mCurrentSelection: kept in step.
  void PointDefault(PPCContext &ctx, uint8_t *base, uint32_t view, const Target &t)
  {
    HighlightControl(ctx, base, view, t.group, t.index);
    if (GetVariable(ctx, base, view, kScreen + ".mCurrentSelection").type == kTypeNumber)
    {
      SetNumber(ctx, base, view, kScreen + ".mCurrentSelection", t.index);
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

  constexpr int kHelpbarId = 300;

  {
    Target t;
    const std::string helpbar = kScreen + ".mScreen.helpbar";
    if (!IsTrue(GetVariable(ctx, base, view, helpbar + "._visible")) ||
        !IsTrue(Invoke(ctx, base, view, helpbar + ".hitTest", {x, y, 0})))
    {
      return t;
    }
    {
    }
    for (int32_t dx = 0; dx <= 300; dx += 15)
    {
      {
        {
          t.id = kHelpbarId + int(n);
          return t;
        }
      }
    }
    return t;
  }

      t.index = GroupItemAt(ctx, base, view, t.group, x, y);
      t.click = kButtonRight;
      return t;
    }
    t.index = GroupItemAt(ctx, base, view, t.group, x, y);
        HighlightControl(ctx, base, view, t.group, t.index);
  Target FindTarget(PPCContext &ctx, uint8_t *base, const Movie &m, int32_t x, int32_t y)
  {
    if (t.id >= 0)
    {
      return t;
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
    return DefaultTarget(ctx, base, m.view, x, y);
  }

  // The cursor came onto the item, or clicks it: the pad buttons to press
  // now (0 for none).
  {
    {
      return 0;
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
    c.u = (float(p.x) - std::floor((sw - vw) * 0.5f)) / vw;
    c.v = (float(p.y) - std::floor((sh - vh) * 0.5f)) / vh;
    return c.u >= 0.0f && c.u <= 1.0f && c.v >= 0.0f && c.v <= 1.0f;
  }

  // ao2_menu_mouse_test_file: the cursor from that file (read every 200 ms);
  {
    static std::string path = REXCVAR_GET(ao2_menu_mouse_test_file);
    static uint32_t next_read = 0;
    static float x = -1.0f, y = -1.0f;
    if (path.empty())
    {
      return false;
    }
    if (int32_t(GetTickCount() - next_read) >= 0)
    {
      next_read = GetTickCount() + 200;
      if (FILE *f = std::fopen(path.c_str(), "r"))
      {
        {
          pending += clicks >= 0 && n > clicks ? n - clicks : 0;
          clicks = n;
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
    pending -= click;
    return true;
  }

  bool g_menu = false; // the cursor is the menus'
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
  int g_test_up = 0;                      // polls until a test click is let go
  bool g_esc = false, g_esc_menu = false; // Esc as last seen, and whether a menu was up when it was pressed
  float g_last_u = -1.0f, g_last_v = -1.0f;
  std::string g_last_movies;
  int g_back_polls = 0;
  int g_click_polls = 0;       // polls the pad buttons of a click are still held for
  int g_hover = -1;           // the item under the cursor (Target.id)
  uint32_t g_hover_movie = 0; // in this GFxMovie
  uint32_t g_settle_until = 0; // the items under the cursor are looked at until then (GetTickCount)
  uint32_t g_point_time = 0;   // when the cursor last pointed at an item (PointAt)
} // namespace

namespace ao2::menumouse
{
  void Attach(rex::ui::Window *window) { g_window = window; }

    std::vector<Movie> movies = Movies(base);
    for (const Movie &m : movies)
    {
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
    for (const Movie &m : movies)
    {
      menu = menu || IsMenu(m);
    }
    // While the game turns the player's camera they are playing, whatever
        for (const Movie &m : movies)
        {
      {
        std::string names;
        for (const Movie &m : movies)
        {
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
    for (const Movie &m : movies)
    {
    for (const Movie &m : movies)
    {
    if (menu)
    {
      Cursor cursor;
      bool on = test || CursorOnPicture(cursor);
      if (test)
      {
        if (test_click)
        {
          g_test_up = 3;
        }
        g_test_up -= g_test_up > 0;
      }
      bool moved = on && (std::fabs(cursor.u - g_last_u) + std::fabs(cursor.v - g_last_v) > 0.0005f);
      if (on)
      {
        g_last_u = cursor.u;
        g_last_v = cursor.v;
      }
      const Movie *screen = nullptr;
      for (const Movie &m : movies)
      {
        if (!IsMenu(m) || g_last_u < 0.0f)
        {
          continue;
        }
        screen = &m;
        float x = g_last_u * m.width, y = g_last_v * m.height;
        if (moved)
        {
          SendMouse(ctx, base, m, kEventMouseMove, x, y);
        }
        if (left != g_left)
        {
          Logf("%s at %.0f %.0f in %s\n", left ? "down" : "up", x, y, m.name.c_str());
        }
      }
      if (moved)
      {
        g_settle_until = GetTickCount() + 200;
      }
      bool settling = int32_t(g_settle_until - GetTickCount()) > 0;
      {
        // The cursor on the stage, as the movie has it from the mouse moves
        // above (the stage is scaled into the viewport). It lags a move until
        // the movie advances: looked at again for a while after one.
        Value mx = GetVariable(ctx, base, screen->view, "_root._xmouse");
        Value my = GetVariable(ctx, base, screen->view, "_root._ymouse");
        int32_t x = mx.type == kTypeNumber ? int32_t(mx.n) : int32_t(g_last_u * screen->width);
        int32_t y = my.type == kTypeNumber ? int32_t(my.n) : int32_t(g_last_v * screen->height);
        int item = target.id;
        // A click points at its item again: the pad may have moved the
        // highlight since the cursor came onto it.
        bool retry = target.retry && GetTickCount() - g_point_time >= kRetryMs;
        if (target.retry)
        {
          g_settle_until = GetTickCount() + 200; // looked at until it took
        }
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
        bool title = screen->name == "AO3Screens.F00_TitleScreen";
        {
          press = item >= 0 && !press ? target.click : item >= 0 ? press : kButtonA;
        }
        if (press)
        {
          g_click_buttons = press;
          g_click_polls = 2;
        }
      }
      if (!screen)
      {
        g_hover = -1;
        g_hover_movie = 0;
      }
      if (right && !g_right)
      {
        g_back_polls = 2;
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
      g_back_polls = 0;
      g_click_polls = 0;
      g_hover = -1;
      g_hover_movie = 0;
    }
    g_left = left;
    g_right = right;
    if (g_back_polls > 0)
    {
      --g_back_polls;
      buttons |= kButtonB;
      changed = true;
    }
    if (g_click_polls > 0)
    {
      --g_click_polls;
      changed = true;
    }
    if (changed)
    {
      store_buttons();
    }
  }
} // namespace ao2::menumouse
